#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <SPI.h>
#include "Adafruit_VL53L0X.h"
#include <Wire.h>

Adafruit_VL53L0X lox = Adafruit_VL53L0X();

// Set inputs and outputs
#define TFT_CS   14 // Pin connected to chip select on the tft driver
#define TFT_RST  15 // Pin connected to reset on the tft driver
#define TFT_RS   16 // Pin connected to register select on the tft driver
#define TFT_SDA  11 // MOSI (default hardware SPI)
#define TFT_SCL  12 // SCK (default hardware SPI)
#define SDA_PIN 8
#define SCL_PIN 9
#define BUTTON_PIN 4
#define XSHUT_PIN 7 // sensor reset pin

const int W = 128, H = 128;
Adafruit_ST7735 tft = Adafruit_ST7735(TFT_CS, TFT_RS, TFT_RST); // hardware SPI
GFXcanvas16 canvas(W, H); // screen buffer

constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// Set color values
const uint16_t BLACK  = rgb(0, 0, 0);
const uint16_t WHITE  = rgb(255, 255, 255);
const uint16_t GREY   = rgb(150, 150, 150);
const uint16_t GREEN  = rgb(0, 220, 80);
const uint16_t ORANGE = rgb(255, 160, 0);
const uint16_t BLUE   = rgb(80, 140, 255);
const uint16_t RED    = rgb(255, 40, 40);

// Averaging
int distanceMM = 0;
long sumMM = 0;
int sampleCount = 0;
const int NUM_SAMPLES = 3;
const int MAX_RANGE_MM = 2000;

bool outOfRange = false;
bool frozen = false;
bool lastButton = HIGH;
unsigned long pressStartButtonHold = 0;

unsigned long previousMillis = 0;
const unsigned long interval = 200;

// -------- Distance Calibration --------

int calibrateDistance(float rawMM) {

  const int N = 12;

  // Average measured distances from Trial 1 and Trial 2
  // All values are in millimeters
  const float measured[N] = {
    120.5,
    229.0,
    325.5,
    423.5,
    525.5,
    620.0,
    715.0,
    810.5,
    894.0,
    975.0,
    1090.0,
    1170.0
  };

  // Actual distances in millimeters
  const float actual[N] = {
    100.0,
    200.0,
    300.0,
    400.0,
    500.0,
    600.0,
    700.0,
    800.0,
    900.0,
    1000.0,
    1100.0,
    1200.0
  };

  // Below calibration range
  if (rawMM <= measured[0]) {
    return max(0, (int)round(rawMM - 20.5));
  }

  // Above calibration range
  if (rawMM >= measured[N - 1]) {
    return (int)round(rawMM + 30.0);
  }

  // Linear interpolation between calibration points
  for (int i = 0; i < N - 1; i++) {

    if (rawMM >= measured[i] && rawMM <= measured[i + 1]) {

      float slope = (actual[i + 1] - actual[i]) /
                    (measured[i + 1] - measured[i]);

      float corrected = actual[i] +
                        slope * (rawMM - measured[i]);

      return (int)round(corrected);
    }
  }

  return (int)round(rawMM);
}

// Prints text in the center of the screen
void centerText(const char* s, int y, uint8_t size, uint16_t color) {
  int16_t x1, y1;
  uint16_t w, h;
  canvas.setTextSize(size);
  canvas.getTextBounds(s, 0, y, &x1, &y1, &w, &h);
  canvas.setCursor((W - w) / 2, y);
  canvas.setTextColor(color);
  canvas.print(s);
}

void drawScreen() {
  const int y_offset = 40;

  canvas.setTextSize(3);
  canvas.setTextWrap(false);
  canvas.fillScreen(BLACK);

  if (frozen) {
    centerText("HOLD", 10, 2, RED);
  }

  if (outOfRange) {
    centerText("--", y_offset, 3, WHITE);
    centerText("cm", 32 + y_offset, 2, WHITE);
  } else {
    int distance = distanceMM;
    if (distance < 0) distance = 0;

    char buf[8];
    snprintf(buf, sizeof(buf), "%.1f", distance / 10.0);

    centerText(buf, y_offset, 3, WHITE);
    centerText("cm", 32 + y_offset, 2, WHITE);
  }

  tft.drawRGBBitmap(0, 0, canvas.getBuffer(), W, H);
}

void setup() {
  Serial.begin(115200);

  tft.initR(INITR_144GREENTAB);
  tft.setSPISpeed(8000000);
  Serial.println("Starting TFT");
  tft.setRotation(2);
  tft.fillScreen(BLACK);

  // Wait up to 2 seconds for Serial, then keep going
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 2000) {
    delay(10);
  }

  Serial.println("Adafruit VL53L0X test.");

  pinMode(XSHUT_PIN, OUTPUT);
  digitalWrite(XSHUT_PIN, LOW);
  delay(10);
  digitalWrite(XSHUT_PIN, HIGH);
  delay(10);

  Wire.begin(SDA_PIN, SCL_PIN);

  if (!lox.begin()) {
    Serial.println(F("Failed to boot VL53L0X"));
    tft.setCursor(5, 50);
    tft.setTextColor(ORANGE);
    tft.setTextSize(1);
    tft.print("VL53L0X not found");
    while (1) delay(100);
  }

  // Long range mode
  lox.configSensor(Adafruit_VL53L0X::VL53L0X_SENSE_LONG_RANGE);

  // Original 50 ms measurement timing budget
  if (!lox.setMeasurementTimingBudgetMicroSeconds(50000)) {
    Serial.println(F("Failed to set timing budget"));
  }

  Serial.println(F("VL53L0X long range continuous ranging\n"));
  lox.startRangeContinuous();

  pinMode(BUTTON_PIN, INPUT_PULLUP);
  lastButton = digitalRead(BUTTON_PIN);
}

void loop() {

  // ---- Sensor reading ----
  if (!frozen && lox.isRangeComplete()) {
    uint16_t raw = lox.readRange();

    if (raw > MAX_RANGE_MM) {
      outOfRange = true;
      sumMM = 0;
      sampleCount = 0;
    } else {
      outOfRange = false;
      sumMM += raw;
      sampleCount++;

      if (sampleCount >= NUM_SAMPLES) {

        // Updated distance calculation with calibration
        distanceMM = calibrateDistance((float)sumMM / NUM_SAMPLES);

        sumMM = 0;
        sampleCount = 0;
      }
    }
  }

  // ---- Button (always checked) ----
  bool button = digitalRead(BUTTON_PIN);

  if (lastButton == HIGH && button == LOW) {
    frozen = !frozen;
    pressStartButtonHold = millis();
    delay(50);
  }

  lastButton = button;

  // Hold for 2 seconds to restart
  if (button == LOW && millis() - pressStartButtonHold > 2000) {
    tft.fillScreen(BLACK);
    tft.setCursor(25, 60);
    tft.setTextColor(GREEN);
    tft.setTextSize(1);
    tft.print("Restarting...");
    delay(1000);
    ESP.restart();
  }

  // ---- Display ----
  unsigned long currentMillis = millis();

  if (currentMillis - previousMillis >= interval) {
    previousMillis = currentMillis;
    drawScreen();
  }
}
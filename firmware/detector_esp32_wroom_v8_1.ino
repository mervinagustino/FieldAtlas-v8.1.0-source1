// =============================================================================
// Field Scanner Test Firmware v8.1.0 Android Bluetooth SPP companion
// Target: classic ESP32-WROOM-32 DevKit, 38-pin, Arduino-ESP32 core 3.x
// Displays: selectable GC9A01 / ILI9341 / ILI9488 TFT (SPI), SSD1309 128x64 OLED (I2C),
//           HD44780 20x4 LCD with PCF8574 backpack at I2C 0x27
// Sensors/analog: RM3100 SPI / MMC5983MA I2C 0x30; MCP6002 envelope -> ADS1256 (preferred)
// TX: GPIO17 -> TC4427 logic input -> MOSFET stage -> search coil
//
// IMPORTANT HARDWARE LIMITS:
// - ESP32 GPIO is 3.3 V only. RX ADC input GPIO34 must never exceed 3.0 V.
//   Feed it a conditioned/envelope receiver output, not an unconditioned coil.
// - TC4427 is a gate driver, not a coil power stage. Do not connect a coil to
//   ESP32 GPIO or directly to the TC4427 output without a correctly designed
//   MOSFET, supply, current limit, and inductive clamp/snubber.
// - TX starts OFF. Long-press GB toggles it only after the external driver has
//   been checked. Default duty is limited to 10%; editable maximum is 25%.
// - MCP6002 is an op amp, not a detector/demodulator. Its conditioned envelope
//   output must remain within the ADS1256 module input rails; never connect a coil.
// - ADS1256 defaults: CS GPIO5 (external 10k pull-up to 3.3V), DRDY GPIO36,
//   shared SCK=18/MOSI=23/MISO=35, AIN0=RX envelope, AINCOM=analog common.
//   Set ADS1256_VREF_VOLTS to the measured module reference. ESP32 GPIO34 is
//   retained as a fallback only when the ADS1256 is not detected.
// - Metal estimates are experimental cosine matches of user-taught receiver signatures. Complete all baselines and teach every class in the chosen mode first.
// - MMC5983MA magnetic hits remain independent and do not identify metal types.
// - Resistivity/voltage are editable reference labels, not measured by this
//   hardware. Void profiles are manual test presets, not automatic void sensing.
// - I2C devices share GPIO21 SDA / GPIO22 SCL. Keep bus pull-ups at 3.3 V or use
//   a bidirectional level shifter, especially with a 5 V LCD backpack.
// - v8.1.0 adds ADS1256 RX acquisition, RX-health telemetry and standard/manual cell capture; PI mode is removed.
// - v8.0 moves the local dashboard, history and manual survey grid to Android over Bluetooth SPP.
// - v8.0 does not start Wi-Fi or an HTTP server; v7.9 remains available for Wi-Fi dashboard use.
// - Physical breakout validation is pending; SPI mode straps, MISO/CS and TFT
//   breakout pins/rotation must be checked on the actual modules before use.
// =============================================================================

#include <Arduino.h>
#include <BluetoothSerial.h>
#include <Wire.h>
#include <SPI.h>
#include <Preferences.h>
#include <esp_system.h>
// LovyanGFX 1.3.1; build-time panel selection in field_atlas_display_v7_9.h.
#include "field_atlas_display_v8_1.h"

#include <Adafruit_NeoPixel.h>
#include <LiquidCrystal_I2C.h>
#include <U8g2lib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

constexpr char FW_VERSION[] = "v8.1.0";
constexpr char SCANNER_NAME[] = "FIELD SCANNER";

// ----------------------------- ESP32 pin map -------------------------------
// Avoids flash pins and common boot-strapping pins on a classic WROOM-32.
constexpr uint8_t PIN_I2C_SDA = 21;
constexpr uint8_t PIN_I2C_SCL = 22;
constexpr uint8_t PIN_TFT_SCK = 18;
constexpr uint8_t PIN_TFT_MOSI = 23;
constexpr uint8_t PIN_TFT_CS = 27;
constexpr uint8_t PIN_TFT_DC = 26;
constexpr uint8_t PIN_TFT_RST = 25;
// Board assumptions: RM3100 breakout is placed in SPI mode (I2CEN LOW);
// dedicated RM3100 CS=GPIO4 and shared SPI MISO=GPIO35. Verify the breakout
// and wiring before use. GPIO35 is input-only and suitable as MISO.
constexpr uint8_t PIN_RM3100_CS = 4;
constexpr uint8_t PIN_SPI_MISO = 35;
constexpr uint8_t PIN_ADS1256_CS = 5;    // GPIO5 strap: hold CS high with external 10k pull-up
constexpr uint8_t PIN_ADS1256_DRDY = 36; // input-only; ADS1256 DRDY output
constexpr uint8_t PIN_TX_DRIVER = 17; // Logic input to TC4427, NOT coil connection
constexpr uint8_t PIN_RX_ADC = 34;    // Fallback only when ADS1256 is not detected
constexpr uint8_t PIN_BUZZER = 19;
constexpr uint8_t PIN_RGB = 16;
constexpr uint8_t PIN_GB = 32;
constexpr uint8_t PIN_NEXT = 33;
constexpr uint8_t PIN_PREV = 14;
constexpr uint8_t PIN_MODE = 13;

constexpr uint8_t LCD_I2C_ADDR = 0x27;
constexpr uint8_t OLED_I2C_ADDR = 0x3C; // Change to 0x3D if that is the OLED address.
constexpr uint8_t MMC5983_ADDR = 0x30;
constexpr uint32_t RM3100_SPI_HZ = 1000000UL; // RM3100 SPI maximum is 1 MHz
constexpr uint32_t ADS1256_SPI_HZ = 1000000UL;
constexpr float ADS1256_VREF_VOLTS = 2.500f; // MUST match measured VREFP-VREFN on the module
constexpr uint8_t ADS1256_DRATE_1000SPS = 0xA1; // 1000 SPS with 7.68 MHz CLKIN
constexpr uint8_t ADS1256_AVERAGE_COUNT = 4;
constexpr uint8_t LCD_COLS = 20;
constexpr uint8_t LCD_ROWS = 4;

FieldAtlasDisplay tft(PIN_TFT_SCK, PIN_TFT_MOSI, PIN_TFT_CS, PIN_TFT_DC, PIN_TFT_RST);
#if FIELD_TFT_DRIVER == 1
constexpr char TFT_DRIVER_NAME[] = "GC9A01";
#elif FIELD_TFT_DRIVER == 2
constexpr char TFT_DRIVER_NAME[] = "ILI9341";
#else
constexpr char TFT_DRIVER_NAME[] = "ILI9488";
#endif
LiquidCrystal_I2C lcd(LCD_I2C_ADDR, LCD_COLS, LCD_ROWS);
U8G2_SSD1309_128X64_NONAME0_1_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);
Adafruit_NeoPixel statusLed(1, PIN_RGB, NEO_GRB + NEO_KHZ800);
Preferences prefs;
BluetoothSerial SerialBT;
bool bluetoothSppReady = false;
uint32_t lastSppTelemetryMs = 0;
uint32_t sppSequence = 0;
char sppCommandLine[80];
char sppDeviceId[13] = "000000000000";
size_t sppCommandLength = 0;
bool sppDiscardUntilNewline = false;
float rxDigitalGain = 1.0f; // Digital response scaling, not MCP600 analog gain.

bool lcdAvailable = false;
bool oledAvailable = false;
bool txPwmReady = false;
bool buzzerPwmReady = false;
bool transmitterEnabled = false; // always OFF at boot
bool receiverBaselineValid = false;
bool rxReadingValid = false;
bool ads1256Available = false;
bool magneticBaselineValid = false;
enum MagSensorSource : uint8_t { MAG_NONE, MAG_RM3100_SPI, MAG_MMC5983MA };
enum AcquisitionMode : uint8_t { ACQ_STANDARD, ACQ_MANUAL_MAG };
MagSensorSource magSensorSource = MAG_NONE;
bool rm3100Available = false;
bool mmc5983Available = false;
float rmBx0 = 0.0f, rmBy0 = 0.0f, rmBz0 = 0.0f;
bool rmBaselineValid = false;
float magX_G = 0.0f, magY_G = 0.0f, magZ_G = 0.0f;
uint8_t anomalyPct = 0;
bool calibrationMode = false;
AcquisitionMode acquisitionMode = ACQ_STANDARD;
bool manualScanActive = false;

constexpr uint8_t TX_LEDC_CHANNEL = 0;
constexpr uint8_t BUZZER_LEDC_CHANNEL = 8; // separate LEDC group on classic ESP32
constexpr uint8_t PWM_BITS = 10;
constexpr uint16_t TX_DUTY_MAX_PCT = 25;
constexpr uint16_t RX_ADC_MAX_MV = 3000;
constexpr uint16_t MODE_DEBOUNCE_MS = 35;
constexpr uint16_t SHORT_DEBOUNCE_MS = 35;
constexpr uint16_t MODE_LONG_PRESS_MS = 800;
constexpr uint16_t MODE_DOUBLE_TAP_MS = 380;
constexpr uint16_t GB_LONG_PRESS_MS = 1200;
constexpr uint16_t CAL_CHORD_MS = 1000;
constexpr uint16_t LCD_REFRESH_MS = 250;
constexpr uint16_t OLED_REFRESH_MS = 150;
constexpr uint16_t TFT_REFRESH_MS = 140;
constexpr uint16_t HIT_BEEP_GAP_MS = 500;

// ------------------------------- Profiles ----------------------------------
enum Category : uint8_t { CAT_NONFER, CAT_FERROUS, CAT_GROUND, CAT_VOID };
enum ProfileMode : uint8_t { MODE_ALL, MODE_NONFER, MODE_FERROUS, MODE_GROUND, MODE_VOID, NUM_MODES };
enum DashTemplate : uint8_t { DASH_WAVE, DASH_BAR };
enum CalField : uint8_t { CAL_TX_HZ, CAL_DUTY, CAL_RX_THRESHOLD, CAL_RESISTIVITY, CAL_REFERENCE_VOLTAGE, CAL_MAG_THRESHOLD, CAL_COLOR, CAL_CLASS_LEARN, NUM_CAL_FIELDS };

struct ProfileDef {
  const char* name;
  const char* shortName;
  uint32_t color;
  Category category;
  uint32_t txHzDefault;
  uint16_t dutyDefaultPct;
  uint16_t rxThresholdDefaultMv;
  float resistivityReference;
  float voltageReference;
  float magThresholdDefaultG;
  uint16_t toneBaseHz;
};

// Defaults are bench-test starting points only, not validated material signatures.
const ProfileDef PROFILES[] = {
  {"Gold",             "GOLD", 0xFFD700, CAT_NONFER, 10000, 10, 35,  2.44f, 1.18f, 0.015f, 1320},
  {"Silver",           "SILVER",0xE0E6ED, CAT_NONFER,  9000, 10, 35,  1.59f, 1.28f, 0.015f, 1540},
  {"Brass / Bronze",   "BRONZE",0xCD7F32,CAT_NONFER, 11000, 10, 40,  7.00f, 1.04f, 0.018f, 1120},
  {"Copper",           "COPPER",0xE87A3E,CAT_NONFER, 12000, 10, 40,  1.72f, 1.22f, 0.018f, 1420},
  {"Platinum",         "PLAT",  0xA8DADC,CAT_NONFER,  8000, 10, 35, 10.60f, 0.96f, 0.015f,  960},
  {"Rhodium",          "RHOD",  0xC77DFF,CAT_NONFER,  8500, 10, 35,  4.51f, 1.02f, 0.015f, 1060},
  {"Palladium",        "PALL",  0x72EFDD,CAT_NONFER,  7500, 10, 35, 10.80f, 0.92f, 0.015f,  910},
  {"Iron",             "IRON",  0xFF3B30,CAT_FERROUS,  5000, 10, 45,  9.71f, 3.85f, 0.020f,  420},
  {"Steel",            "STEEL", 0xFF7A00,CAT_FERROUS,  6000, 10, 45, 18.00f, 3.45f, 0.020f,  510},
  {"Nickel",           "NICKEL",0xFFBE0B,CAT_FERROUS,  7000, 10, 40,  6.99f, 2.95f, 0.018f,  640},
  {"Chromium",         "CHROME",0x4CC9F0,CAT_FERROUS,  8000, 10, 40, 12.90f, 2.35f, 0.018f,  760},
  {"Sand dry",         "SAND",  0xF4A261,CAT_GROUND,   5000, 10, 50,460.00f, 0.52f, 0.025f,  840},
  {"Soil moist",       "MOIST", 0x2EC4B6,CAT_GROUND,   5000, 10, 50, 42.00f, 1.72f, 0.025f, 1180},
  {"Void: water test", "V-WATER",0x00B4D8,CAT_VOID,    5000, 10, 50, 15.00f, 1.80f, 0.030f,  980},
  {"Void: air test",   "V-AIR", 0xF1FAEE,CAT_VOID,    5000, 10, 50,1000.00f,0.30f, 0.030f,  720},
  {"Void: filled test", "V-FILL",0xB5179E,CAT_VOID,    5000, 10, 50,100.00f, 1.00f, 0.030f,  860}
};
constexpr uint8_t NUM_PROFILES = sizeof(PROFILES) / sizeof(PROFILES[0]);
constexpr uint8_t NUM_METAL_PROFILES = 11; // Gold through Chromium; ground/void profiles are excluded.

struct ProfileCal {
  uint16_t schema;
  uint16_t dutyPct;
  uint32_t txHz;
  uint16_t rxThresholdMv;
  uint16_t reserved;
  float resistivityReference;
  float voltageReference;
  float magThresholdG;
  uint32_t colorRgb;
  float rxBaselineMv;
  uint8_t rxBaselineValid;
  uint8_t padding[3];
};
ProfileCal profileCal[NUM_PROFILES];

struct SavedReading {
  uint8_t valid;
  uint8_t signalPct;
  uint16_t rxMilliVolts;
  float deltaBG;
  uint32_t txHz;
};
SavedReading lastSaved = {};

// Per-class normalized receiver response signatures, learned from known samples.
// The response vector contains one receiver measurement at each metal profile's TX frequency.
struct MetalSignature {
  uint16_t schema;
  uint8_t valid;
  uint8_t reserved;
  float response[NUM_METAL_PROFILES];
};
MetalSignature metalSignatures[NUM_METAL_PROFILES];

// ------------------------------- State -------------------------------------
float bx0 = 0.0f, by0 = 0.0f, bz0 = 0.0f;
float deltaB_G = 0.0f;
float rxBaselineMv = 0.0f;
float liveRxMv = 0.0f;
float rxExcessMv = 0.0f;
uint8_t signalPct = 0;
bool magnetometerHit = false;
bool magneticReadingValid = false;
bool magneticDeltaValid = false;
bool receiverHit = false;
bool targetLocked = false;
int8_t classifiedProfile = -1;
uint8_t classifierSimilarityPct = 0;
bool classifierSweepActive = false;
uint8_t sweepIndex = 0;
uint8_t sweepStart = 0;
uint8_t sweepEnd = 0;
bool sweepAwaitingSample = false;
uint32_t sweepFrequencyChangedAtMs = 0;
uint8_t sweepPeakSignalPct = 0;
bool sweepReceiverHit = false;
uint8_t currentProfile = 0;
ProfileMode currentMode = MODE_ALL;
DashTemplate dashTemplate = DASH_WAVE;
CalField selectedCalField = CAL_TX_HZ;
uint32_t lastButtonActionMs = 0;
uint32_t buzzerOffAtMs = 0;
uint32_t lastHitBeepMs = 0;
uint32_t lastLcdUpdateMs = 0;
uint32_t lastOledUpdateMs = 0;
uint32_t lastTftUpdateMs = 0;
uint32_t lastLoopMs = 0;
uint32_t lastSensorReadMs = 0;
char infoBanner[24] = "BOOT";
uint32_t infoBannerUntilMs = 0;
constexpr uint8_t WAVE_LEN = 96;
uint8_t rxTrend[WAVE_LEN];
uint8_t rxTrendIndex = 0;

struct ButtonState {
  uint8_t pin;
  bool rawDown;
  bool stableDown;
  bool longHandled;
  bool pressedEvent;
  bool releasedEvent;
  uint32_t rawChangedAtMs;
  uint32_t pressedAtMs;
};
ButtonState keyGB   = {PIN_GB, false, false, false, false, false, 0, 0};
ButtonState keyNext = {PIN_NEXT, false, false, false, false, false, 0, 0};
ButtonState keyPrev = {PIN_PREV, false, false, false, false, false, 0, 0};
ButtonState keyMode = {PIN_MODE, false, false, false, false, false, 0, 0};
bool calChordActive = false;
bool calChordHandled = false;
bool suppressNextPrev = false;
uint32_t calChordStartedAtMs = 0;
bool modeTapPending = false;
uint32_t modeTapAtMs = 0;

// ----------------------------- Color helpers -------------------------------
constexpr uint16_t C_BLACK = 0x0000;
constexpr uint16_t C_WHITE = 0xFFFF;
constexpr uint16_t C_DARK = 0x4208;
constexpr uint16_t C_GRAY = 0x8410;
constexpr uint16_t C_CYAN = 0x07FF;
constexpr uint16_t C_GREEN = 0x07E0;
constexpr uint16_t C_RED = 0xF800;

uint16_t rgb888To565(uint32_t rgb) {
  return (uint16_t)((((rgb >> 16) & 0xF8) << 8) | (((rgb >> 8) & 0xFC) << 3) | ((rgb & 0xFF) >> 3));
}

// ----------------------------- Prototypes ----------------------------------
void setInfo(const char* text);
void playToneMs(uint16_t hz, uint16_t durationMs);
void serviceBuzzer();
void applyTxCalibration();
void setTransmitter(bool enabled);
void setAcquisitionMode(AcquisitionMode mode);
void cycleAcquisitionMode();
void applyModeShortPress();
bool currentMagBaselineValid();
const char* acquisitionModeName();
void saveCurrentCalibration();
void saveCurrentReading();
void performGroundBalance();
void updateSensors();
void handleButtons();
void drawMainTft();
void drawLcd();
void drawOled();
void cycleProfile(int8_t direction);
void adjustCalibration(int8_t direction);
void writeTextLine(uint8_t row, const char* text);
void loadMetalSignatures();
void captureMetalSignature();
bool allMetalBaselinesValid();
bool allModeSignaturesValid();
void resetClassifierSweep();
void clearMetalSignatures();
uint8_t metalBaselineCount();
uint8_t metalSignatureCount();

// ----------------------------- I2C/sensors ---------------------------------
bool i2cPresent(uint8_t address) {
  Wire.beginTransmission(address);
  return Wire.endTransmission() == 0;
}

bool writeMMCReg(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(MMC5983_ADDR);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

void initMMC5983() {
  writeMMCReg(0x0A, 0x80); // CTRL1 soft reset
  delay(15);
  writeMMCReg(0x0A, 0x00);
  delay(5);
}

bool readMMC5983Gauss(float &gx, float &gy, float &gz) {
  if (!writeMMCReg(0x09, 0x01)) return false; // CTRL0: trigger measurement
  uint32_t start = millis();
  bool ready = false;
  while ((uint32_t)(millis() - start) < 20U) {
    Wire.beginTransmission(MMC5983_ADDR);
    Wire.write(0x08); // STATUS
    if (Wire.endTransmission(false) == 0 && Wire.requestFrom(MMC5983_ADDR, (uint8_t)1) == 1) {
      if (Wire.read() & 0x01) { ready = true; break; }
    }
    delayMicroseconds(150);
  }
  if (!ready) return false;

  Wire.beginTransmission(MMC5983_ADDR);
  Wire.write(0x00); // XOUT0
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(MMC5983_ADDR, (uint8_t)7) != 7) return false;
  uint8_t b[7];
  for (uint8_t i = 0; i < 7; i++) b[i] = (uint8_t)Wire.read();

  uint32_t rx = ((uint32_t)b[0] << 10) | ((uint32_t)b[1] << 2) | ((b[6] >> 6) & 0x03);
  uint32_t ry = ((uint32_t)b[2] << 10) | ((uint32_t)b[3] << 2) | ((b[6] >> 4) & 0x03);
  uint32_t rz = ((uint32_t)b[4] << 10) | ((uint32_t)b[5] << 2) | ((b[6] >> 2) & 0x03);
  constexpr float COUNTS_PER_G = 16384.0f;
  gx = ((float)rx - 131072.0f) / COUNTS_PER_G;
  gy = ((float)ry - 131072.0f) / COUNTS_PER_G;
  gz = ((float)rz - 131072.0f) / COUNTS_PER_G;
  return true;
}

// ------------------------------ RM3100 SPI ---------------------------------
// RM3100 register reads use bit 7 set in the address byte; writes clear it.
// Each transfer is bounded by its own SPI transaction and <= 1 MHz clock.
uint8_t rmReadRegister(uint8_t reg) {
  SPI.beginTransaction(SPISettings(RM3100_SPI_HZ, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_RM3100_CS, LOW);
  SPI.transfer((uint8_t)(reg | 0x80));
  uint8_t value = SPI.transfer(0x00);
  digitalWrite(PIN_RM3100_CS, HIGH);
  SPI.endTransaction();
  return value;
}

bool rmWriteRegister(uint8_t reg, uint8_t value) {
  SPI.beginTransaction(SPISettings(RM3100_SPI_HZ, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_RM3100_CS, LOW);
  SPI.transfer((uint8_t)(reg & 0x7F));
  SPI.transfer(value);
  digitalWrite(PIN_RM3100_CS, HIGH);
  SPI.endTransaction();
  return true;
}

bool rmReadRegisters(uint8_t first, uint8_t *out, size_t count) {
  if (!out || count == 0) return false;
  SPI.beginTransaction(SPISettings(RM3100_SPI_HZ, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_RM3100_CS, LOW);
  SPI.transfer((uint8_t)(first | 0x80));
  for (size_t i = 0; i < count; ++i) out[i] = SPI.transfer(0x00);
  digitalWrite(PIN_RM3100_CS, HIGH);
  SPI.endTransaction();
  return true;
}

int32_t rmSigned24(const uint8_t *p) {
  int32_t value = ((int32_t)p[0] << 16) | ((int32_t)p[1] << 8) | p[2];
  if (value & 0x00800000L) value |= (int32_t)0xFF000000UL;
  return value;
}

bool initRM3100() {
  pinMode(PIN_RM3100_CS, OUTPUT);
  digitalWrite(PIN_RM3100_CS, HIGH);
  // Reject a floating/absent SPI bus before configuration (RM3100 REVID is 0x36).
  uint8_t revision = rmReadRegister(0x36);
  if (revision == 0x00 || revision == 0xFF) return false;
  // Configure X/Y/Z cycle count = 200 (registers 0x04..0x09), a moderate
  // sensitivity/noise compromise. TMRC=0x92 selects a low-rate continuous
  // measurement cadence. CMM=0x79 enables continuous XYZ conversions.
  rmWriteRegister(0x04, 0x00); rmWriteRegister(0x05, 0xC8);
  rmWriteRegister(0x06, 0x00); rmWriteRegister(0x07, 0xC8);
  rmWriteRegister(0x08, 0x00); rmWriteRegister(0x09, 0xC8);
  rmWriteRegister(0x0B, 0x92);
  rmWriteRegister(0x01, 0x79);
  delay(45);
  return true;
}

bool readRM3100Gauss(float &gx, float &gy, float &gz) {
  uint32_t started = millis();
  while ((uint32_t)(millis() - started) < 55U) {
    if (rmReadRegister(0x34) & 0x80) {
      uint8_t raw[9];
      if (!rmReadRegisters(0x24, raw, sizeof(raw))) return false;
      const float countsPerMicroTesla = 0.3671f * 200.0f + 1.5f;
      gx = (float)rmSigned24(&raw[0]) / countsPerMicroTesla / 100.0f;
      gy = (float)rmSigned24(&raw[3]) / countsPerMicroTesla / 100.0f;
      gz = (float)rmSigned24(&raw[6]) / countsPerMicroTesla / 100.0f;
      return true;
    }
    delay(1);
  }
  return false;
}

const char *magSourceName() {
  switch (magSensorSource) {
    case MAG_RM3100_SPI: return "rm3100_spi";
    case MAG_MMC5983MA: return "mmc5983ma";
    default: return "none";
  }
}

bool currentMagBaselineValid() {
  if (magSensorSource == MAG_RM3100_SPI) return rmBaselineValid;
  if (magSensorSource == MAG_MMC5983MA) return magneticBaselineValid;
  return false;
}

const char* acquisitionModeName() {
  return acquisitionMode == ACQ_MANUAL_MAG ? "MANUAL_MAG" : "STANDARD";
}

const char* rxAdcSourceName() {
  return ads1256Available ? "ADS1256" : "ESP32_ADC";
}

bool readSelectedMagGauss(float &gx, float &gy, float &gz) {
  if (magSensorSource == MAG_RM3100_SPI && readRM3100Gauss(gx, gy, gz)) return true;
  if (magSensorSource == MAG_MMC5983MA && readMMC5983Gauss(gx, gy, gz)) return true;
  // A lost preferred sensor falls back to the validated MMC5983MA I2C device.
  if (magSensorSource == MAG_RM3100_SPI && mmc5983Available && readMMC5983Gauss(gx, gy, gz)) {
    magSensorSource = MAG_MMC5983MA;
    bx0 = prefs.getFloat("bx", 0.0f); by0 = prefs.getFloat("by", 0.0f); bz0 = prefs.getFloat("bz", 0.0f);
    magneticBaselineValid = prefs.getBool("mbok", false);
    return true;
  }
  return false;
}

// ADS1256 low-level SPI helpers. ADS1256 uses SPI mode 1; RM3100 uses mode 0.
// All transactions are short and CS is high whenever another SPI device is used.
bool ads1256WaitReady(uint32_t timeoutMs) {
  const uint32_t started = millis();
  while (digitalRead(PIN_ADS1256_DRDY) != LOW) {
    if ((uint32_t)(millis() - started) >= timeoutMs) return false;
    delayMicroseconds(50);
  }
  return true;
}

bool ads1256WaitNotReady(uint32_t timeoutMs) {
  const uint32_t started = millis();
  while (digitalRead(PIN_ADS1256_DRDY) == LOW) {
    if ((uint32_t)(millis() - started) >= timeoutMs) return false;
    delayMicroseconds(20);
  }
  return true;
}

void ads1256Command(uint8_t command) {
  SPI.beginTransaction(SPISettings(ADS1256_SPI_HZ, MSBFIRST, SPI_MODE1));
  digitalWrite(PIN_ADS1256_CS, LOW);
  SPI.transfer(command);
  digitalWrite(PIN_ADS1256_CS, HIGH);
  SPI.endTransaction();
}

bool ads1256WriteRegisters(uint8_t first, const uint8_t *values, uint8_t count) {
  if (!values || count == 0) return false;
  SPI.beginTransaction(SPISettings(ADS1256_SPI_HZ, MSBFIRST, SPI_MODE1));
  digitalWrite(PIN_ADS1256_CS, LOW);
  SPI.transfer((uint8_t)(0x50U | (first & 0x0FU))); // WREG
  SPI.transfer((uint8_t)(count - 1U));
  for (uint8_t i = 0; i < count; i++) SPI.transfer(values[i]);
  digitalWrite(PIN_ADS1256_CS, HIGH);
  SPI.endTransaction();
  return true;
}

uint8_t ads1256ReadRegister(uint8_t reg) {
  SPI.beginTransaction(SPISettings(ADS1256_SPI_HZ, MSBFIRST, SPI_MODE1));
  digitalWrite(PIN_ADS1256_CS, LOW);
  SPI.transfer((uint8_t)(0x10U | (reg & 0x0FU))); // RREG
  SPI.transfer(0x00); // one register
  delayMicroseconds(10); // RREG t6 minimum for the 7.68 MHz ADC clock
  const uint8_t value = SPI.transfer(0xFF);
  digitalWrite(PIN_ADS1256_CS, HIGH);
  SPI.endTransaction();
  return value;
}

bool ads1256ReadRaw(int32_t &raw) {
  if (!ads1256WaitReady(12)) return false;
  SPI.beginTransaction(SPISettings(ADS1256_SPI_HZ, MSBFIRST, SPI_MODE1));
  digitalWrite(PIN_ADS1256_CS, LOW);
  SPI.transfer(0x01); // RDATA
  delayMicroseconds(10); // t6 before shifting conversion data
  uint32_t code = ((uint32_t)SPI.transfer(0xFF) << 16);
  code |= ((uint32_t)SPI.transfer(0xFF) << 8);
  code |= SPI.transfer(0xFF);
  digitalWrite(PIN_ADS1256_CS, HIGH);
  SPI.endTransaction();
  if (code & 0x00800000UL) code |= 0xFF000000UL;
  raw = (int32_t)code; // 24-bit binary two's-complement
  return true;
}

bool initADS1256() {
  pinMode(PIN_ADS1256_CS, OUTPUT);
  digitalWrite(PIN_ADS1256_CS, HIGH);
  pinMode(PIN_ADS1256_DRDY, INPUT); // GPIO36 is input-only; ADS1256 actively drives DRDY.
  ads1256Command(0xFE); // RESET
  if (!ads1256WaitReady(250)) return false;
  ads1256Command(0x0F); // SDATAC
  delayMicroseconds(10);
  // STATUS: MSB first, ACAL off, input buffer off. MUX: AIN0-AINCOM.
  // ADCON: PGA=1, sensor-detect off, CLKOUT off. DRATE=1000 SPS at 7.68 MHz.
  const uint8_t cfg[] = {0x00, 0x08, 0x00, ADS1256_DRATE_1000SPS};
  if (!ads1256WriteRegisters(0x00, cfg, sizeof(cfg))) return false;
  ads1256Command(0xF0); // SELFCAL
  if (!ads1256WaitNotReady(20) || !ads1256WaitReady(250)) return false;
  // Verify register readback to avoid treating a floating MISO bus as an ADC.
  if (ads1256ReadRegister(0x01) != 0x08 ||
      ads1256ReadRegister(0x02) != 0x00 ||
      ads1256ReadRegister(0x03) != ADS1256_DRATE_1000SPS) return false;
  int32_t discard;
  return ads1256ReadRaw(discard);
}

// Reads an already rectified/envelope receiver output. No raw coil signal here.
// ADS1256 is preferred. GPIO34 is retained as a compatibility fallback only
// when ADS1256 register readback fails during initialization.
uint16_t readReceiverEnvelopeMv() {
  rxReadingValid = false;
  if (ads1256Available) {
    int64_t sum = 0;
    for (uint8_t i = 0; i < ADS1256_AVERAGE_COUNT; i++) {
      int32_t raw;
      if (!ads1256ReadRaw(raw)) return 0;
      sum += raw;
    }
    const float meanCode = (float)sum / ADS1256_AVERAGE_COUNT;
    const float mvF = meanCode * (2.0f * ADS1256_VREF_VOLTS / 8388607.0f) * 1000.0f;
    if (!isfinite(mvF)) return 0;
    const float bounded = constrain(mvF, 0.0f, (float)RX_ADC_MAX_MV);
    rxReadingValid = true;
    return (uint16_t)(bounded + 0.5f);
  }
  uint32_t sum = 0;
  constexpr uint8_t SAMPLES = 12;
  for (uint8_t i = 0; i < SAMPLES; i++) sum += (uint16_t)analogReadMilliVolts(PIN_RX_ADC);
  uint16_t mv = (uint16_t)(sum / SAMPLES);
  if (mv > RX_ADC_MAX_MV) mv = RX_ADC_MAX_MV;
  rxReadingValid = true;
  return mv;
}

// -------------------------- Profiles and storage ---------------------------
const char* modeLabel(ProfileMode mode) {
  switch (mode) {
    case MODE_NONFER: return "NONFER";
    case MODE_FERROUS: return "FERROUS";
    case MODE_GROUND: return "GROUND";
    case MODE_VOID: return "VOID TEST";
    case MODE_ALL:
    default: return "ALL";
  }
}

bool profileMatchesMode(uint8_t index, ProfileMode mode) {
  if (mode == MODE_ALL) return true;
  return PROFILES[index].category == (Category)(mode - 1);
}

uint8_t nextProfileInMode(uint8_t start, int8_t direction) {
  int16_t index = start;
  for (uint8_t tries = 0; tries < NUM_PROFILES; tries++) {
    index = (index + direction + NUM_PROFILES) % NUM_PROFILES;
    if (profileMatchesMode((uint8_t)index, currentMode)) return (uint8_t)index;
  }
  return start;
}

void loadCalibrations() {
  for (uint8_t i = 0; i < NUM_PROFILES; i++) {
    profileCal[i].schema = 1;
    profileCal[i].dutyPct = PROFILES[i].dutyDefaultPct;
    profileCal[i].txHz = PROFILES[i].txHzDefault;
    profileCal[i].rxThresholdMv = PROFILES[i].rxThresholdDefaultMv;
    profileCal[i].reserved = 0;
    profileCal[i].resistivityReference = PROFILES[i].resistivityReference;
    profileCal[i].voltageReference = PROFILES[i].voltageReference;
    profileCal[i].magThresholdG = PROFILES[i].magThresholdDefaultG;
    profileCal[i].colorRgb = PROFILES[i].color;
    profileCal[i].rxBaselineMv = 0.0f;
    profileCal[i].rxBaselineValid = 0;
    memset(profileCal[i].padding, 0, sizeof(profileCal[i].padding));
    char key[8];
    snprintf(key, sizeof(key), "c%02u", (unsigned)i);
    if (prefs.getBytesLength(key) == sizeof(ProfileCal)) {
      ProfileCal saved;
      if (prefs.getBytes(key, &saved, sizeof(saved)) == sizeof(saved) && saved.schema == 1 &&
          saved.txHz >= 500 && saved.txHz <= 50000 && saved.dutyPct >= 1 &&
          saved.dutyPct <= TX_DUTY_MAX_PCT && saved.rxThresholdMv <= RX_ADC_MAX_MV &&
          saved.resistivityReference >= 0.0f && saved.voltageReference >= 0.0f &&
          saved.magThresholdG >= 0.0005f && saved.magThresholdG <= 2.0f &&
          saved.colorRgb <= 0xFFFFFFUL && saved.rxBaselineMv >= 0.0f &&
          saved.rxBaselineMv <= RX_ADC_MAX_MV && saved.rxBaselineValid <= 1) {
        profileCal[i] = saved;
      }
    }
  }
}

void loadMetalSignatures() {
  for (uint8_t i = 0; i < NUM_METAL_PROFILES; i++) {
    memset(&metalSignatures[i], 0, sizeof(MetalSignature));
    char key[8];
    snprintf(key, sizeof(key), "m%02u", (unsigned)i);
    if (prefs.getBytesLength(key) != sizeof(MetalSignature)) continue;
    MetalSignature saved;
    if (prefs.getBytes(key, &saved, sizeof(saved)) != sizeof(saved) || saved.schema != 1 || !saved.valid) continue;
    bool valid = true;
    float norm2 = 0.0f;
    for (uint8_t j = 0; j < NUM_METAL_PROFILES; j++) {
      if (!isfinite(saved.response[j]) || saved.response[j] < 0.0f || saved.response[j] > 1.01f) valid = false;
      norm2 += saved.response[j] * saved.response[j];
    }
    if (valid && norm2 > 0.25f && norm2 < 1.75f) metalSignatures[i] = saved;
  }
}

bool allMetalBaselinesValid() {
  for (uint8_t i = 0; i < NUM_METAL_PROFILES; i++) {
    if (!profileCal[i].rxBaselineValid) return false;
  }
  return true;
}

bool allModeSignaturesValid() {
  uint8_t start = 0;
  uint8_t end = NUM_METAL_PROFILES;
  if (currentMode == MODE_NONFER) end = 7;
  else if (currentMode == MODE_FERROUS) start = 7;
  else if (currentMode != MODE_ALL) return false;
  for (uint8_t i = start; i < end; i++) if (!metalSignatures[i].valid) return false;
  return end > start;
}

uint8_t metalBaselineCount() {
  uint8_t count = 0;
  for (uint8_t i = 0; i < NUM_METAL_PROFILES; i++) if (profileCal[i].rxBaselineValid) count++;
  return count;
}

uint8_t metalSignatureCount() {
  uint8_t count = 0;
  for (uint8_t i = 0; i < NUM_METAL_PROFILES; i++) if (metalSignatures[i].valid) count++;
  return count;
}

void clearMetalSignatures() {
  for (uint8_t i = 0; i < NUM_METAL_PROFILES; i++) {
    char key[8];
    snprintf(key, sizeof(key), "m%02u", (unsigned)i);
    if (metalSignatures[i].valid || prefs.getBytesLength(key) > 0) prefs.remove(key);
    memset(&metalSignatures[i], 0, sizeof(MetalSignature));
  }
  resetClassifierSweep();
}

void resetClassifierSweep() {
  sweepAwaitingSample = false;
  sweepIndex = sweepStart;
  sweepPeakSignalPct = 0;
  sweepReceiverHit = false;
  classifiedProfile = -1;
  classifierSimilarityPct = 0;
}

void saveCurrentCalibration() {
  char key[8];
  snprintf(key, sizeof(key), "c%02u", (unsigned)currentProfile);
  profileCal[currentProfile].schema = 1;
  prefs.putBytes(key, &profileCal[currentProfile], sizeof(ProfileCal));
  setInfo("CAL SAVED");
  playToneMs(1450, 80);
}

void loadSavedReading(uint8_t index) {
  char key[8];
  snprintf(key, sizeof(key), "s%02u", (unsigned)index);
  SavedReading saved = {};
  if (prefs.getBytesLength(key) == sizeof(SavedReading)) {
    prefs.getBytes(key, &saved, sizeof(saved));
  }
  lastSaved = saved;
}

void saveCurrentReading() {
  SavedReading saved;
  saved.valid = 1;
  saved.signalPct = signalPct;
  saved.rxMilliVolts = (uint16_t)liveRxMv;
  saved.deltaBG = deltaB_G;
  saved.txHz = profileCal[currentProfile].txHz;
  char key[8];
  snprintf(key, sizeof(key), "s%02u", (unsigned)currentProfile);
  prefs.putBytes(key, &saved, sizeof(saved));
  lastSaved = saved;
  setInfo("READING SAVED");
  playToneMs(1480, 70);
  delay(60);
  playToneMs(1900, 90);
}

void cycleProfile(int8_t direction) {
  currentProfile = nextProfileInMode(currentProfile, direction);
  rxBaselineMv = profileCal[currentProfile].rxBaselineMv;
  receiverBaselineValid = profileCal[currentProfile].rxBaselineValid != 0;
  loadSavedReading(currentProfile);
  setInfo(PROFILES[currentProfile].name);
  applyTxCalibration();
  playToneMs(direction > 0 ? 940 : 720, 55);
}

// -------------------------- TX/RX calibration ------------------------------
void applyTxCalibration() {
  if (acquisitionMode != ACQ_STANDARD) {
    transmitterEnabled = false;
    if (txPwmReady) ledcWrite(PIN_TX_DRIVER, 0);
    return;
  }
  if (!txPwmReady) return;
  ProfileCal &cal = profileCal[currentProfile];
  if (ledcChangeFrequency(PIN_TX_DRIVER, cal.txHz, PWM_BITS) == 0) {
    transmitterEnabled = false;
    ledcWrite(PIN_TX_DRIVER, 0);
    setInfo("TX PWM ERROR");
    return;
  }
  uint32_t duty = ((1UL << PWM_BITS) - 1UL) * cal.dutyPct / 100UL;
  ledcWrite(PIN_TX_DRIVER, transmitterEnabled ? duty : 0);
}

void setTransmitter(bool enabled) {
  if (enabled && acquisitionMode != ACQ_STANDARD) {
    setInfo("TX OFF IN MAG SCAN");
    playToneMs(480, 140);
    return;
  }
  if (enabled && !txPwmReady) {
    transmitterEnabled = false;
    setInfo("TX PWM ERROR");
    playToneMs(420, 150);
    return;
  }
  transmitterEnabled = enabled;
  applyTxCalibration();
  if (transmitterEnabled && !receiverBaselineValid) setInfo("RX ZERO NEEDED");
  else setInfo(transmitterEnabled ? "TX ENABLED" : "TX OFF");
  playToneMs(transmitterEnabled ? 1150 : 650, 100);
}

void setAcquisitionMode(AcquisitionMode mode) {
  if (mode == acquisitionMode) return;
  acquisitionMode = mode;
  manualScanActive = false;
  classifierSweepActive = false;
  resetClassifierSweep();
  if (mode != ACQ_STANDARD && transmitterEnabled) setTransmitter(false);
  if (mode == ACQ_MANUAL_MAG) {
    setInfo(currentMagBaselineValid() ? "MANUAL MAG READY" : "MANUAL MAG ZERO REQ");
  } else {
    setInfo("STANDARD PROFILE SCAN");
  }
  playToneMs(mode == ACQ_MANUAL_MAG ? 1020 : 1320, 80);
}

void cycleAcquisitionMode() {
  AcquisitionMode next = acquisitionMode == ACQ_STANDARD ? ACQ_MANUAL_MAG : ACQ_STANDARD;
  setAcquisitionMode(next);
}

void adjustCalibration(int8_t direction) {
  ProfileCal &cal = profileCal[currentProfile];
  switch (selectedCalField) {
    case CAL_TX_HZ:
      cal.txHz = (uint32_t)constrain((int32_t)cal.txHz + direction * 250, 500L, 50000L);
      cal.rxBaselineValid = 0; receiverBaselineValid = false;
      clearMetalSignatures();
      applyTxCalibration();
      break;
    case CAL_DUTY:
      cal.dutyPct = (uint16_t)constrain((int)cal.dutyPct + direction, 1, (int)TX_DUTY_MAX_PCT);
      cal.rxBaselineValid = 0; receiverBaselineValid = false;
      clearMetalSignatures();
      applyTxCalibration();
      break;
    case CAL_RX_THRESHOLD:
      cal.rxThresholdMv = (uint16_t)constrain((int)cal.rxThresholdMv + direction * 5, 5, (int)RX_ADC_MAX_MV);
      break;
    case CAL_RESISTIVITY:
      cal.resistivityReference += direction * (cal.resistivityReference >= 100.0f ? 10.0f : 0.1f);
      if (cal.resistivityReference < 0.1f) cal.resistivityReference = 0.1f;
      if (cal.resistivityReference > 1000000.0f) cal.resistivityReference = 1000000.0f;
      break;
    case CAL_REFERENCE_VOLTAGE:
      cal.voltageReference += direction * 0.05f;
      if (cal.voltageReference < 0.0f) cal.voltageReference = 0.0f;
      if (cal.voltageReference > 30.0f) cal.voltageReference = 30.0f;
      break;
    case CAL_MAG_THRESHOLD:
      cal.magThresholdG += direction * 0.001f;
      if (cal.magThresholdG < 0.0005f) cal.magThresholdG = 0.0005f;
      if (cal.magThresholdG > 2.0f) cal.magThresholdG = 2.0f;
      break;
    case CAL_COLOR: {
      const uint32_t palette[] = {0xFFD700, 0xE0E6ED, 0xCD7F32, 0xE87A3E, 0xA8DADC, 0xC77DFF, 0x72EFDD, 0xFF3B30, 0xFF7A00, 0xFFBE0B, 0x4CC9F0, 0xF4A261, 0x2EC4B6, 0x00B4D8, 0xF1FAEE, 0xB5179E};
      constexpr uint8_t paletteCount = sizeof(palette) / sizeof(palette[0]);
      uint8_t pos = 0;
      for (uint8_t i = 0; i < paletteCount; i++) if (cal.colorRgb == palette[i]) { pos = i; break; }
      pos = (uint8_t)((pos + (direction > 0 ? 1 : paletteCount - 1)) % paletteCount);
      cal.colorRgb = palette[pos];
      break;
    }
    default: break;
  }
  playToneMs(direction > 0 ? 1040 : 820, 25);
}

void setInfo(const char* text) {
  snprintf(infoBanner, sizeof(infoBanner), "%s", text);
  infoBannerUntilMs = millis() + 1400;
}

// ------------------------------- Audio -------------------------------------
void playToneMs(uint16_t hz, uint16_t durationMs) {
  if (!buzzerPwmReady) return;
  ledcWriteTone(PIN_BUZZER, hz < 80 ? 80 : hz);
  buzzerOffAtMs = millis() + durationMs;
}

void serviceBuzzer() {
  if (buzzerOffAtMs && (int32_t)(millis() - buzzerOffAtMs) >= 0) {
    ledcWrite(PIN_BUZZER, 0);
    buzzerOffAtMs = 0;
  }
}

// ------------------------------ Calibration -------------------------------
void performGroundBalance() {
  classifierSweepActive = false;
  sweepAwaitingSample = false;
  if (transmitterEnabled) applyTxCalibration();
  float sx = 0.0f, sy = 0.0f, sz = 0.0f;
  uint32_t rxSum = 0;
  constexpr uint8_t SAMPLE_COUNT = 24;
  uint8_t good = 0;
  uint8_t rxGood = 0;
  MagSensorSource baselineSource = magSensorSource;
  for (uint8_t i = 0; i < SAMPLE_COUNT; i++) {
    float x, y, z;
    if (readSelectedMagGauss(x, y, z)) {
      if (baselineSource != magSensorSource) {
        // Never mix vectors from different sensors into one calibration.
        sx = sy = sz = 0.0f; good = 0; baselineSource = magSensorSource;
      }
      sx += x; sy += y; sz += z; good++;
    }
    if (transmitterEnabled) {
      const uint16_t rx = readReceiverEnvelopeMv();
      if (rxReadingValid) { rxSum += rx; rxGood++; }
    }
    delay(3);
  }
  if (good > 0) {
    if (baselineSource == MAG_RM3100_SPI) {
      rmBx0 = sx / good; rmBy0 = sy / good; rmBz0 = sz / good;
      rmBaselineValid = true;
      prefs.putFloat("rbx", rmBx0); prefs.putFloat("rby", rmBy0); prefs.putFloat("rbz", rmBz0);
      prefs.putBool("rbok", true);
    } else if (baselineSource == MAG_MMC5983MA) {
      bx0 = sx / good; by0 = sy / good; bz0 = sz / good;
      magneticBaselineValid = true;
      prefs.putFloat("bx", bx0); prefs.putFloat("by", by0); prefs.putFloat("bz", bz0);
      prefs.putBool("mbok", true);
    }
  }
  if (transmitterEnabled && rxGood >= (SAMPLE_COUNT * 3U / 4U)) {
    rxBaselineMv = (float)rxSum / rxGood;
    receiverBaselineValid = true;
    profileCal[currentProfile].rxBaselineMv = rxBaselineMv;
    profileCal[currentProfile].rxBaselineValid = 1;
    clearMetalSignatures();
    char calKey[8];
    snprintf(calKey, sizeof(calKey), "c%02u", (unsigned)currentProfile);
    prefs.putBytes(calKey, &profileCal[currentProfile], sizeof(ProfileCal));
  } else if (transmitterEnabled) {
    receiverBaselineValid = false;
    profileCal[currentProfile].rxBaselineValid = 0;
    char calKey[8];
    snprintf(calKey, sizeof(calKey), "c%02u", (unsigned)currentProfile);
    prefs.putBytes(calKey, &profileCal[currentProfile], sizeof(ProfileCal));
    setInfo("RX ADC INVALID");
  }
  if (good == 0 && !transmitterEnabled) {
    setInfo(magSensorSource == MAG_NONE ? "NO MAG SENSOR" : "MAG READ ERROR");
    playToneMs(420, 160);
    return;
  }
  if (good > 0 && transmitterEnabled && receiverBaselineValid) setInfo("M + RX ZEROED");
  else if (good > 0 && transmitterEnabled) setInfo("MAG ZERO / RX ERROR");
  else if (good > 0) setInfo("MAG ZEROED TX OFF");
  else setInfo(receiverBaselineValid ? "RX ZEROED - NO MAG" : "RX ZERO FAILED");
  playToneMs(1050, 80);
}

void captureMetalSignature() {
  if (acquisitionMode != ACQ_STANDARD) {
    transmitterEnabled = false;
    if (txPwmReady) ledcWrite(PIN_TX_DRIVER, 0);
    setInfo("TX LOCKED OUTSIDE STANDARD");
    playToneMs(480, 140);
    return;
  }
  if (currentProfile >= NUM_METAL_PROFILES) {
    setInfo("SELECT METAL PROFILE");
    playToneMs(480, 140);
    return;
  }
  if (!transmitterEnabled || !txPwmReady) {
    setInfo("ENABLE TX TO TEACH");
    playToneMs(480, 140);
    return;
  }
  if (!allMetalBaselinesValid()) {
    setInfo("ZERO ALL 11 METALS");
    playToneMs(420, 180);
    return;
  }

  setInfo("CAPTURING SAMPLE");
  playToneMs(1500, 70);
  MetalSignature learned = {};
  learned.schema = 1;
  learned.valid = 1;
  float raw[NUM_METAL_PROFILES];
  float norm2 = 0.0f;
  bool failed = false;
  for (uint8_t i = 0; i < NUM_METAL_PROFILES; i++) {
    if (ledcChangeFrequency(PIN_TX_DRIVER, profileCal[i].txHz, PWM_BITS) == 0) {
      failed = true;
      break;
    }
    uint32_t duty = ((1UL << PWM_BITS) - 1UL) * profileCal[i].dutyPct / 100UL;
    ledcWrite(PIN_TX_DRIVER, duty);
    delay(35); // allow the transmitter and receiver envelope to settle
    uint16_t mv = readReceiverEnvelopeMv();
    if (!rxReadingValid) { failed = true; break; }
    raw[i] = fabsf((float)mv - profileCal[i].rxBaselineMv);
    norm2 += raw[i] * raw[i];
  }
  if (failed) {
    transmitterEnabled = false;
    if (txPwmReady) ledcWrite(PIN_TX_DRIVER, 0);
    setInfo("RX ADC/TX ERROR - OFF");
    playToneMs(430, 180);
    return;
  }
  applyTxCalibration();
  if (norm2 < 25.0f) {
    setInfo("SAMPLE TOO WEAK");
    playToneMs(430, 180);
    return;
  }
  float norm = sqrtf(norm2);
  for (uint8_t i = 0; i < NUM_METAL_PROFILES; i++) learned.response[i] = raw[i] / norm;
  metalSignatures[currentProfile] = learned;
  char key[8];
  snprintf(key, sizeof(key), "m%02u", (unsigned)currentProfile);
  prefs.putBytes(key, &learned, sizeof(learned));
  resetClassifierSweep();
  char msg[24];
  snprintf(msg, sizeof(msg), "LEARNED %s", PROFILES[currentProfile].shortName);
  setInfo(msg);
  playToneMs(1750, 80);
  delay(60);
  playToneMs(2100, 100);
}

// ------------------------------- Sensors -----------------------------------
float sweepResponse[NUM_METAL_PROFILES] = {};

void classifyMetalResponse() {
  float norm2 = 0.0f;
  for (uint8_t i = sweepStart; i < sweepEnd; i++) norm2 += sweepResponse[i] * sweepResponse[i];
  if (!sweepReceiverHit || norm2 < 25.0f) {
    classifiedProfile = -1;
    classifierSimilarityPct = 0;
    return;
  }
  float norm = sqrtf(norm2);
  int8_t bestIndex = -1;
  float bestSimilarity = 0.0f;
  float secondSimilarity = 0.0f;
  for (uint8_t candidate = 0; candidate < NUM_METAL_PROFILES; candidate++) {
    if (!metalSignatures[candidate].valid || !profileMatchesMode(candidate, currentMode)) continue;
    float dot = 0.0f;
    for (uint8_t i = sweepStart; i < sweepEnd; i++) {
      float observed = sweepResponse[i] / norm;
      dot += observed * metalSignatures[candidate].response[i];
    }
    if (dot > bestSimilarity) {
      secondSimilarity = bestSimilarity;
      bestSimilarity = dot;
      bestIndex = (int8_t)candidate;
    } else if (dot > secondSimilarity) {
      secondSimilarity = dot;
    }
  }
  classifierSimilarityPct = (uint8_t)constrain((int)(bestSimilarity * 100.0f + 0.5f), 0, 100);
  bool clearWinner = (bestSimilarity - secondSimilarity) >= 0.05f;
  classifiedProfile = (bestIndex >= 0 && classifierSimilarityPct >= 80 && clearWinner) ? bestIndex : -1;
}

void updateSensors() {
  uint32_t now = millis();
  if ((uint32_t)(now - lastSensorReadMs) < 30U) return;
  lastSensorReadMs = now;

  float gx, gy, gz;
  magneticReadingValid = readSelectedMagGauss(gx, gy, gz);
  magneticDeltaValid = false;
  if (magneticReadingValid) {
    magX_G = gx; magY_G = gy; magZ_G = gz;
    float baseX = (magSensorSource == MAG_RM3100_SPI) ? rmBx0 : bx0;
    float baseY = (magSensorSource == MAG_RM3100_SPI) ? rmBy0 : by0;
    float baseZ = (magSensorSource == MAG_RM3100_SPI) ? rmBz0 : bz0;
    bool baseValid = (magSensorSource == MAG_RM3100_SPI) ? rmBaselineValid : magneticBaselineValid;
    if (baseValid) {
      float dx = gx - baseX, dy = gy - baseY, dz = gz - baseZ;
      deltaB_G = sqrtf(dx * dx + dy * dy + dz * dz);
      magneticDeltaValid = true;
    } else deltaB_G = 0.0f;
  } else {
    deltaB_G = 0.0f;
  }

  ProfileCal &cal = profileCal[currentProfile];
  bool activeMagBaselineValid = (magSensorSource == MAG_RM3100_SPI) ? rmBaselineValid :
                                (magSensorSource == MAG_MMC5983MA && magneticBaselineValid);
  magnetometerHit = magneticReadingValid && magneticDeltaValid && activeMagBaselineValid && deltaB_G >= cal.magThresholdG;
  float magRatio = (magneticReadingValid && magneticDeltaValid && activeMagBaselineValid && cal.magThresholdG > 0.0f) ? (deltaB_G / cal.magThresholdG) : 0.0f;
  // anomalyPct is a magnetic threshold-relative response, not probability or similarity.
  anomalyPct = magnetometerHit ? (uint8_t)constrain((int)(magRatio * 50.0f + 0.5f), 0, 100) : 0;
  uint8_t magPct = (uint8_t)constrain((int)(magRatio * 50.0f + 0.5f), 0, 100);

  bool metalMode = (currentMode == MODE_ALL || currentMode == MODE_NONFER || currentMode == MODE_FERROUS);
  bool canSweep = acquisitionMode == ACQ_STANDARD && transmitterEnabled && !calibrationMode && metalMode && allMetalBaselinesValid() && allModeSignaturesValid();
  if (canSweep) {
    uint8_t newStart = (currentMode == MODE_FERROUS) ? 7 : 0;
    uint8_t newEnd = (currentMode == MODE_NONFER) ? 7 : ((currentMode == MODE_FERROUS) ? 11 : NUM_METAL_PROFILES);
    if (!classifierSweepActive || sweepStart != newStart || sweepEnd != newEnd) {
      classifierSweepActive = true;
      sweepStart = newStart;
      sweepEnd = newEnd;
      resetClassifierSweep();
    }
    if (!sweepAwaitingSample) {
      sweepIndex = (sweepIndex < sweepStart || sweepIndex >= sweepEnd) ? sweepStart : sweepIndex;
      if (ledcChangeFrequency(PIN_TX_DRIVER, profileCal[sweepIndex].txHz, PWM_BITS) == 0) {
        transmitterEnabled = false;
        ledcWrite(PIN_TX_DRIVER, 0);
        classifierSweepActive = false;
        setInfo("TX SWEEP ERROR");
        return;
      }
      uint32_t duty = ((1UL << PWM_BITS) - 1UL) * profileCal[sweepIndex].dutyPct / 100UL;
      ledcWrite(PIN_TX_DRIVER, duty);
      sweepFrequencyChangedAtMs = now;
      sweepAwaitingSample = true;
      return;
    }
    if ((uint32_t)(now - sweepFrequencyChangedAtMs) < 15U) return;

    liveRxMv = readReceiverEnvelopeMv();
    if (!rxReadingValid) {
      transmitterEnabled = false;
      if (txPwmReady) ledcWrite(PIN_TX_DRIVER, 0);
      classifierSweepActive = false;
      sweepAwaitingSample = false;
      setInfo("RX ADC TIMEOUT - TX OFF");
      return;
    }
    ProfileCal &pointCal = profileCal[sweepIndex];
    float pointExcess = fabsf(liveRxMv - pointCal.rxBaselineMv);
    float adjustedResponse = pointExcess * rxDigitalGain;
    sweepResponse[sweepIndex] = adjustedResponse;
    float ratio = (pointCal.rxThresholdMv > 0) ? adjustedResponse / (float)pointCal.rxThresholdMv : 0.0f;
    uint8_t pointPct = (uint8_t)constrain((int)(ratio * 50.0f + 0.5f), 0, 100);
    if (pointPct > sweepPeakSignalPct) sweepPeakSignalPct = pointPct;
    if (ratio >= 1.0f) sweepReceiverHit = true;
    rxExcessMv = pointExcess;
    sweepAwaitingSample = false;
    sweepIndex++;

    if (sweepIndex >= sweepEnd) {
      classifyMetalResponse();
      receiverHit = sweepReceiverHit;
      targetLocked = magnetometerHit || receiverHit;
      signalPct = (magPct > sweepPeakSignalPct) ? magPct : sweepPeakSignalPct;
      if (targetLocked && (uint32_t)(now - lastHitBeepMs) >= HIT_BEEP_GAP_MS) {
        playToneMs(PROFILES[currentProfile].toneBaseHz, 45);
        lastHitBeepMs = now;
      }
      sweepIndex = sweepStart;
      sweepPeakSignalPct = 0;
      sweepReceiverHit = false;
    }
  } else {
    classifierSweepActive = false;
    sweepAwaitingSample = false;
    classifiedProfile = -1;
    classifierSimilarityPct = 0;
    if (acquisitionMode == ACQ_MANUAL_MAG) {
      // Manual surveying is magnetometer-only; receiver/TX values are not used as metal identity.
      liveRxMv = 0;
      rxReadingValid = false;
      rxExcessMv = 0.0f;
      receiverHit = false;
      targetLocked = magnetometerHit;
      signalPct = magneticDeltaValid ? magPct : 0;
    } else {
      liveRxMv = readReceiverEnvelopeMv();
      if (!rxReadingValid && transmitterEnabled) {
        transmitterEnabled = false;
        if (txPwmReady) ledcWrite(PIN_TX_DRIVER, 0);
        setInfo("RX ADC TIMEOUT - TX OFF");
      }
      rxExcessMv = (receiverBaselineValid && rxReadingValid) ? fabsf(liveRxMv - rxBaselineMv) : 0.0f;
      receiverHit = transmitterEnabled && receiverBaselineValid && rxReadingValid && (rxExcessMv * rxDigitalGain) >= cal.rxThresholdMv;
      targetLocked = magnetometerHit || receiverHit;
      float rxRatio = (cal.rxThresholdMv > 0 && rxReadingValid) ? (rxExcessMv * rxDigitalGain) / (float)cal.rxThresholdMv : 0.0f;
      float peakRatio = fmaxf(rxRatio, magRatio);
      signalPct = (uint8_t)constrain((int)(peakRatio * 50.0f + 0.5f), 0, 100);
    }
    if (targetLocked && (uint32_t)(now - lastHitBeepMs) >= HIT_BEEP_GAP_MS) {
      playToneMs(PROFILES[currentProfile].toneBaseHz, 45);
      lastHitBeepMs = now;
    }
  }

  int y = 207 - (int)constrain(rxExcessMv * 0.08f, 0.0f, 20.0f);
  rxTrend[rxTrendIndex] = (uint8_t)y;
  rxTrendIndex = (rxTrendIndex + 1) % WAVE_LEN;
}

// ------------------------------- Buttons -----------------------------------
void updateButton(ButtonState &button, uint32_t now) {
  button.pressedEvent = false;
  button.releasedEvent = false;
  bool raw = (digitalRead(button.pin) == LOW);
  if (raw != button.rawDown) {
    button.rawDown = raw;
    button.rawChangedAtMs = now;
  }
  if (button.rawDown != button.stableDown &&
      (uint32_t)(now - button.rawChangedAtMs) >= SHORT_DEBOUNCE_MS) {
    button.stableDown = button.rawDown;
    if (button.stableDown) {
      button.pressedAtMs = now;
      button.longHandled = false;
      button.pressedEvent = true;
    } else {
      button.releasedEvent = true;
    }
  }
}

void handleButtons() {
  uint32_t now = millis();
  updateButton(keyGB, now);
  updateButton(keyNext, now);
  updateButton(keyPrev, now);
  updateButton(keyMode, now);

  // NEXT+PREV quick tap toggles display graph; holding enters/leaves calibration.
  bool chord = keyNext.stableDown && keyPrev.stableDown && !keyGB.stableDown && !keyMode.stableDown;
  if (chord) {
    if (!calChordActive) {
      calChordActive = true;
      calChordHandled = false;
      calChordStartedAtMs = now;
    }
    if (!calChordHandled && (uint32_t)(now - calChordStartedAtMs) >= CAL_CHORD_MS) {
      calibrationMode = !calibrationMode;
      classifierSweepActive = false;
      resetClassifierSweep();
      if (transmitterEnabled) applyTxCalibration();
      calChordHandled = true;
      selectedCalField = CAL_TX_HZ;
      setInfo(calibrationMode ? "CAL MENU" : "SCAN MENU");
      playToneMs(calibrationMode ? 1500 : 900, 90);
    }
    return;
  }
  if (calChordActive) {
    if (!calChordHandled) {
      dashTemplate = (dashTemplate == DASH_WAVE) ? DASH_BAR : DASH_WAVE;
      setInfo(dashTemplate == DASH_WAVE ? "VIEW WAVE" : "VIEW BAR");
      playToneMs(dashTemplate == DASH_WAVE ? 1200 : 1400, 50);
    }
    calChordActive = false;
    calChordHandled = false;
    suppressNextPrev = true;
    return;
  }
  if (suppressNextPrev) {
    if (!keyNext.stableDown && !keyPrev.stableDown) suppressNextPrev = false;
    return;
  }

  if (keyMode.stableDown && !keyMode.longHandled &&
      (uint32_t)(now - keyMode.pressedAtMs) >= MODE_LONG_PRESS_MS) {
    keyMode.longHandled = true;
    modeTapPending = false;
    if (calibrationMode) {
      saveCurrentCalibration();
      calibrationMode = false;
    } else {
      saveCurrentReading();
    }
    return;
  }
  if (keyMode.releasedEvent && !keyMode.longHandled) {
    if (calibrationMode) {
      selectedCalField = (CalField)((selectedCalField + 1) % NUM_CAL_FIELDS);
      playToneMs(1180, 35);
      lastButtonActionMs = now;
      return;
    }
    if (modeTapPending) {
      const uint32_t gap = now - modeTapAtMs;
      if (gap <= MODE_DOUBLE_TAP_MS) {
        modeTapPending = false;
        cycleAcquisitionMode();
        lastButtonActionMs = now;
        return;
      }
      // A late second tap starts a new pair; commit the earlier single tap first.
      modeTapPending = false;
      applyModeShortPress();
    }
    modeTapPending = true;
    modeTapAtMs = now;
    return;
  }

  if (modeTapPending && !keyMode.stableDown &&
      (uint32_t)(now - modeTapAtMs) > MODE_DOUBLE_TAP_MS) {
    modeTapPending = false;
    applyModeShortPress();
    lastButtonActionMs = now;
  }

  if (keyGB.stableDown && !keyGB.longHandled &&
      (uint32_t)(now - keyGB.pressedAtMs) >= GB_LONG_PRESS_MS) {
    keyGB.longHandled = true;
    setTransmitter(!transmitterEnabled);
    return;
  }
  if (keyGB.releasedEvent && !keyGB.longHandled) {
    if (calibrationMode) {
      if (selectedCalField == CAL_CLASS_LEARN) captureMetalSignature();
      else if (transmitterEnabled) performGroundBalance();
      else { setInfo("ENABLE TX FOR RX CAL"); playToneMs(500, 100); }
    } else {
      performGroundBalance();
    }
    lastButtonActionMs = now;
    return;
  }

  if (keyNext.releasedEvent) {
    if (calibrationMode) adjustCalibration(+1);
    else cycleProfile(+1);
    lastButtonActionMs = now;
    return;
  }
  if (keyPrev.releasedEvent) {
    if (calibrationMode) adjustCalibration(-1);
    else cycleProfile(-1);
    lastButtonActionMs = now;
    return;
  }
}

void applyModeShortPress() {
  currentMode = (ProfileMode)((currentMode + 1) % NUM_MODES);
  if (!profileMatchesMode(currentProfile, currentMode)) {
    currentProfile = nextProfileInMode(currentProfile, 1);
    rxBaselineMv = profileCal[currentProfile].rxBaselineMv;
    receiverBaselineValid = profileCal[currentProfile].rxBaselineValid != 0;
    loadSavedReading(currentProfile);
    applyTxCalibration();
  }
  setInfo(modeLabel(currentMode));
  playToneMs(880 + currentMode * 160, 60);
}

// ----------------------------- I2C LCD -------------------------------------
void writeTextLine(uint8_t row, const char* text) {
  lcd.setCursor(0, row);
  uint8_t col = 0;
  while (col < LCD_COLS) {
    char ch = text[col];
    if (ch == '\0') {
      while (col < LCD_COLS) { lcd.print(' '); col++; }
      return;
    }
    lcd.print(ch);
    col++;
  }
}

const char* calFieldName(CalField field) {
  switch (field) {
    case CAL_TX_HZ: return "TX FREQ";
    case CAL_DUTY: return "TX DUTY";
    case CAL_RX_THRESHOLD: return "RX THRESH";
    case CAL_RESISTIVITY: return "RES REF";
    case CAL_REFERENCE_VOLTAGE: return "VOLT REF";
    case CAL_MAG_THRESHOLD: return "MAG THRESH";
    case CAL_COLOR: return "COLOR";
    case CAL_CLASS_LEARN: return "LEARN SAMPLE";
    default: return "CAL";
  }
}

void drawLcd() {
  if (!lcdAvailable) return;
  uint32_t now = millis();
  if ((uint32_t)(now - lastLcdUpdateMs) < LCD_REFRESH_MS) return;
  lastLcdUpdateMs = now;

  char lines[LCD_ROWS][LCD_COLS + 1];
  for (uint8_t r = 0; r < LCD_ROWS; r++) memset(lines[r], 0, LCD_COLS + 1);
  ProfileCal &cal = profileCal[currentProfile];
  char a[12], b[12];
  dtostrf(cal.resistivityReference, 1, 1, a);
  dtostrf(cal.voltageReference, 1, 2, b);

  if (calibrationMode) {
    bool selectedMagBaseline = (magSensorSource == MAG_RM3100_SPI) ? rmBaselineValid :
                               (magSensorSource == MAG_MMC5983MA && magneticBaselineValid);
    snprintf(lines[0], sizeof(lines[0]), "CAL %s MAG:%s", PROFILES[currentProfile].shortName,
             magnetometerHit ? "HIT" : (selectedMagBaseline ? "OK" : "ZERO?"));
    switch (selectedCalField) {
      case CAL_TX_HZ: snprintf(lines[1], sizeof(lines[1]), ">TX FREQ %lu", (unsigned long)cal.txHz); break;
      case CAL_DUTY: snprintf(lines[1], sizeof(lines[1]), ">TX DUTY %u%%", (unsigned)cal.dutyPct); break;
      case CAL_RX_THRESHOLD: snprintf(lines[1], sizeof(lines[1]), ">RX THRESH %umV", (unsigned)cal.rxThresholdMv); break;
      case CAL_RESISTIVITY: snprintf(lines[1], sizeof(lines[1]), ">RES %s Ohm", a); break;
      case CAL_REFERENCE_VOLTAGE: snprintf(lines[1], sizeof(lines[1]), ">V REF %sV", b); break;
      case CAL_MAG_THRESHOLD: snprintf(lines[1], sizeof(lines[1]), ">MAG %0.3fG", cal.magThresholdG); break;
      case CAL_COLOR: snprintf(lines[1], sizeof(lines[1]), ">COLOR %06lX", (unsigned long)cal.colorRgb); break;
      case CAL_CLASS_LEARN: snprintf(lines[1], sizeof(lines[1]), ">LEARN %s SAMPLE", PROFILES[currentProfile].shortName); break;
      default: snprintf(lines[1], sizeof(lines[1]), ">CAL SETTING"); break;
    }
    if (selectedCalField == CAL_CLASS_LEARN) {
      snprintf(lines[2], sizeof(lines[2]), "GB=TEACH ALL FREQ");
      snprintf(lines[3], sizeof(lines[3]), "M:%u/11 Z:%u/11", (unsigned)metalSignatureCount(), (unsigned)metalBaselineCount());
    } else {
      snprintf(lines[2], sizeof(lines[2]), "MAG:%s SIG:%u%%", magnetometerHit ? "HIT" : "OK", (unsigned)signalPct);
      if (classifiedProfile >= 0) {
        snprintf(lines[3], sizeof(lines[3]), "EST:%s SIM:%u%%", PROFILES[(uint8_t)classifiedProfile].shortName, (unsigned)classifierSimilarityPct);
      } else {
        snprintf(lines[3], sizeof(lines[3]), "RX:%umV M:%u/11", (unsigned)liveRxMv, (unsigned)metalSignatureCount());
      }
    }
  } else {
    if (acquisitionMode == ACQ_MANUAL_MAG) {
      snprintf(lines[0], sizeof(lines[0]), "%s %s", PROFILES[currentProfile].shortName,
               targetLocked ? "MAG ANOMALY" : "MANUAL MAG");
      snprintf(lines[1], sizeof(lines[1]), "%s %s", manualScanActive ? "SURVEY RUN" : "SURVEY READY", magSourceName());
    } else {
      snprintf(lines[0], sizeof(lines[0]), "%s %s", PROFILES[currentProfile].shortName,
               targetLocked ? "TARGET" : "READY");
      snprintf(lines[1], sizeof(lines[1]), "TX%s %uHz D%u%%",
               transmitterEnabled ? "ON" : "OFF", (unsigned)(uint16_t)cal.txHz,
               (unsigned)(uint8_t)cal.dutyPct);
    }
    char bar[10];
    uint8_t filled = (uint8_t)((signalPct * 9U + 99U) / 100U);
    for (uint8_t i = 0; i < 9; i++) bar[i] = (i < filled) ? '#' : '.';
    bar[9] = '\0';
    // LCD row 3 is a 9-segment strength bar; row 4 shows hit state and
    // the relative strength percentage (not classification confidence).
    snprintf(lines[2], sizeof(lines[2]), "SIG:[%s] %3u%%", bar, (unsigned)signalPct);
    snprintf(lines[3], sizeof(lines[3]), "%s %u%%",
             targetLocked ? "TARGET HIT" : "NO TARGET", (unsigned)signalPct);
  }
  for (uint8_t r = 0; r < LCD_ROWS; r++) writeTextLine(r, lines[r]);
}

// ----------------------------- SSD1309 OLED -------------------------------
void drawOled() {
  if (!oledAvailable) return;
  uint32_t now = millis();
  if ((uint32_t)(now - lastOledUpdateMs) < OLED_REFRESH_MS) return;
  lastOledUpdateMs = now;
  char line[24];
  oled.firstPage();
  do {
    oled.setFont(u8g2_font_6x10_tf);
    snprintf(line, sizeof(line), "%s %s", FW_VERSION, PROFILES[currentProfile].shortName);
    oled.drawStr(0, 10, line);
    snprintf(line, sizeof(line), "TX:%s %luHz", transmitterEnabled ? "ON" : "OFF",
             (unsigned long)profileCal[currentProfile].txHz);
    oled.drawStr(0, 23, line);
    if (classifiedProfile >= 0) snprintf(line, sizeof(line), "EST:%s SIM:%u%%", PROFILES[(uint8_t)classifiedProfile].shortName, (unsigned)classifierSimilarityPct);
    else snprintf(line, sizeof(line), "%s SIG:%u%%", targetLocked ? "HIT" : "SCAN", (unsigned)signalPct);
    oled.drawStr(0, 36, line);
    if (magSensorSource == MAG_NONE) snprintf(line, sizeof(line), "RX:%umV MAG:N/A", (unsigned)liveRxMv);
    else snprintf(line, sizeof(line), "RX:%umV dB:%0.3fG", (unsigned)liveRxMv, deltaB_G);
    oled.drawStr(0, 49, line);
    oled.drawFrame(0, 54, 120, 9);
    oled.drawBox(1, 55, (uint8_t)(signalPct * 118U / 100U), 7);
  } while (oled.nextPage());
}

// ------------------------ Geometry-aware TFT --------------------------------
float dashboardScale() {
  float sx = (float)tft.width() / 240.0f;
  float sy = (float)tft.height() / 240.0f;
  return (sx < sy) ? sx : sy;
}
int16_t dashboardOriginX() { return (int16_t)((tft.width() - 240.0f * dashboardScale()) * 0.5f); }
int16_t dashboardOriginY() { return (int16_t)((tft.height() - 240.0f * dashboardScale()) * 0.5f); }
int16_t dx(float x) { return dashboardOriginX() + (int16_t)(x * dashboardScale() + 0.5f); }
int16_t dy(float y) { return dashboardOriginY() + (int16_t)(y * dashboardScale() + 0.5f); }
uint8_t dTextSize(uint8_t size) { uint8_t n = (uint8_t)(size * dashboardScale() + 0.5f); return n ? n : 1; }

void drawCentered(const char* text, int16_t y, uint8_t size, uint16_t color) {
  uint8_t textSize = dTextSize(size);
  int16_t nativeY = dy(y);
  tft.setTextSize(textSize); tft.setTextColor(color); tft.setTextWrap(false);
  int16_t textWidth = (int16_t)tft.textWidth(text);
  int16_t x = tft.width() / 2 - textWidth / 2;
  if (x < 2) x = 2;
  tft.setCursor(x, nativeY); tft.print(text);
}

void drawTftGraph() {
  const uint16_t color = targetLocked ? rgb888To565(profileCal[currentProfile].colorRgb) : C_CYAN;
  tft.drawRoundRect(dx(68), dy(184), (int16_t)(104 * dashboardScale()), (int16_t)(27 * dashboardScale()), (int16_t)(6 * dashboardScale()), C_DARK);
  if (dashTemplate == DASH_BAR) {
    uint16_t fillW = (uint16_t)((uint16_t)signalPct * 96U / 100U);
    if (fillW > 0) tft.fillRect(dx(72), dy(192), (int16_t)(fillW * dashboardScale()), (int16_t)(11 * dashboardScale()), color);
    tft.drawFastHLine(dx(72), dy(207), (int16_t)(96 * dashboardScale()), C_GRAY);
  } else {
    for (uint8_t i = 1; i < WAVE_LEN; i++) {
      uint8_t prev = (uint8_t)((rxTrendIndex + i - 1) % WAVE_LEN);
      uint8_t cur = (uint8_t)((rxTrendIndex + i) % WAVE_LEN);
      int16_t x0 = dx(73 + (float)((uint16_t)(i - 1) * 94U) / (WAVE_LEN - 1));
      int16_t x1 = dx(73 + (float)((uint16_t)i * 94U) / (WAVE_LEN - 1));
      tft.drawLine(x0, dy(rxTrend[prev]), x1, dy(rxTrend[cur]), color);
    }
  }
}

void drawCircularSignalBar() {
  // Dotted circular gauge around the GC9A01 perimeter. The bar level is the
  // same normalized signal-strength value shown on the LCD and center label.
  constexpr uint8_t SEGMENTS = 96;
  const float RADIUS = 109.0f * dashboardScale();
  const float START_ANGLE = -1.5707963f;
  constexpr float TAU = 6.2831853f;
  uint8_t litCount = (uint8_t)((signalPct * SEGMENTS + 99U) / 100U);
  uint16_t activeColor = targetLocked ? rgb888To565(profileCal[currentProfile].colorRgb) : C_CYAN;
  for (uint8_t i = 0; i < SEGMENTS; i++) {
    float angle = START_ANGLE + TAU * (float)i / (float)SEGMENTS;
    int16_t x = tft.width() / 2 + (int16_t)(cosf(angle) * RADIUS + 0.5f);
    int16_t y = tft.height() / 2 + (int16_t)(sinf(angle) * RADIUS + 0.5f);
    tft.fillCircle(x, y, (int16_t)(3 * dashboardScale() + 0.5f), (i < litCount) ? activeColor : C_DARK);
  }
}

void drawMainTft() {
  uint32_t now = millis();
  if ((uint32_t)(now - lastTftUpdateMs) < TFT_REFRESH_MS) return;
  lastTftUpdateMs = now;
  char line[28], val[12];
  ProfileCal &cal = profileCal[currentProfile];
  dtostrf(cal.resistivityReference, 1, 1, val);
  tft.fillScreen(C_BLACK);
  tft.drawCircle(tft.width() / 2, tft.height() / 2, (int16_t)(118 * dashboardScale()), C_DARK);
  tft.drawCircle(tft.width() / 2, tft.height() / 2, (int16_t)(116 * dashboardScale()), C_DARK);
  drawCircularSignalBar();
  snprintf(line, sizeof(line), "%s | %s", modeLabel(currentMode), FW_VERSION);
  drawCentered(line, 14, 1, C_GRAY);
  drawCentered(PROFILES[currentProfile].name, 34, 2,
               targetLocked ? rgb888To565(profileCal[currentProfile].colorRgb) : C_WHITE);
  const char *txStatus = transmitterEnabled ? "TX ENABLED" :
                         (acquisitionMode == ACQ_MANUAL_MAG ? "TX OFF - MAG ONLY" : "TX OFF");
  drawCentered(txStatus, 53, 1, transmitterEnabled ? C_GREEN : C_GRAY);
  snprintf(line, sizeof(line), "%lu Hz", (unsigned long)cal.txHz);
  drawCentered(line, 66, 2, C_WHITE);
  char status[24];
  if (acquisitionMode == ACQ_MANUAL_MAG) {
    snprintf(status, sizeof(status), "%s %u%%", targetLocked ? "MAG ANOMALY" : "MANUAL MAG", (unsigned)signalPct);
    drawCentered(status, 91, 1, targetLocked ? rgb888To565(profileCal[currentProfile].colorRgb) : C_CYAN);
  } else if (classifiedProfile >= 0) {
    snprintf(status, sizeof(status), "HIT EST %s SIM %u%%", PROFILES[(uint8_t)classifiedProfile].shortName, (unsigned)classifierSimilarityPct);
    drawCentered(status, 91, 1, targetLocked ? rgb888To565(profileCal[currentProfile].colorRgb) : C_CYAN);
  } else {
    snprintf(status, sizeof(status), "%s %u%%", targetLocked ? "TARGET HIT" : "SCANNING", (unsigned)signalPct);
    drawCentered(status, 91, 2, targetLocked ? rgb888To565(profileCal[currentProfile].colorRgb) : C_CYAN);
  }
  if (acquisitionMode == ACQ_MANUAL_MAG)
    snprintf(line, sizeof(line), "MAG SIG %u%%", (unsigned)signalPct);
  else
    snprintf(line, sizeof(line), "SIG %u%% RX %umV", (unsigned)signalPct, (unsigned)liveRxMv);
  drawCentered(line, 132, 1, C_WHITE);
  snprintf(line, sizeof(line), "Rref %s Ohm*m", val);
  drawCentered(line, 146, 1, C_GRAY);
  snprintf(line, sizeof(line), "Vref %0.2fV DUTY %u%%", cal.voltageReference, (unsigned)cal.dutyPct);
  drawCentered(line, 160, 1, C_GRAY);
  if ((int32_t)(infoBannerUntilMs - now) > 0) drawCentered(infoBanner, 174, 1, C_GREEN);
  if (magSensorSource == MAG_NONE) snprintf(line, sizeof(line), "MAG:N/A");
  else snprintf(line, sizeof(line), "MAG:%s dB:%0.3fG", magSourceName(), deltaB_G);
  drawCentered(line, 187, 1, C_GRAY);
  drawTftGraph();
  if (calibrationMode) drawCentered("CAL: MODE=FIELD NEXT/PREV=ADJUST", 218, 1, C_GREEN);
  else drawCentered("MODE TAP=CATEGORY 2X=SCAN HOLD=SAVE", 218, 1, C_GRAY);
}


// ----------------------- Android Bluetooth SPP bridge -----------------------
void sendSppState() {
  if (!bluetoothSppReady || !SerialBT.hasClient()) return;
  ProfileCal &cal = profileCal[currentProfile];
  char magX[24], magY[24], magZ[24], delta[24], anomaly[12], signal[12], rxExcess[24], rxEnvelope[24];
  char classified[12], similarity[12];
  if (magneticReadingValid) {
    snprintf(magX, sizeof(magX), "%.6f", magX_G);
    snprintf(magY, sizeof(magY), "%.6f", magY_G);
    snprintf(magZ, sizeof(magZ), "%.6f", magZ_G);
  } else { strcpy(magX, "null"); strcpy(magY, "null"); strcpy(magZ, "null"); }
  if (magneticDeltaValid) { snprintf(delta, sizeof(delta), "%.6f", deltaB_G); snprintf(anomaly, sizeof(anomaly), "%u", (unsigned)anomalyPct); }
  else { strcpy(delta, "null"); strcpy(anomaly, "null"); }
  if ((receiverBaselineValid && rxReadingValid) || magneticDeltaValid) snprintf(signal, sizeof(signal), "%u", (unsigned)signalPct);
  else strcpy(signal, "null");
  if (receiverBaselineValid && rxReadingValid) snprintf(rxExcess, sizeof(rxExcess), "%.1f", rxExcessMv);
  else strcpy(rxExcess, "null");
  if (rxReadingValid) snprintf(rxEnvelope, sizeof(rxEnvelope), "%.1f", liveRxMv);
  else strcpy(rxEnvelope, "null");
  if (classifiedProfile >= 0) {
    snprintf(classified, sizeof(classified), "%d", (int)classifiedProfile);
    snprintf(similarity, sizeof(similarity), "%u", (unsigned)classifierSimilarityPct);
  } else { strcpy(classified, "null"); strcpy(similarity, "null"); }
  char json[1000];
  const int n = snprintf(json, sizeof(json),
    "{\"protocolVersion\":1,\"seq\":%lu,\"deviceId\":\"%s\",\"firmwareVersion\":\"%s\",\"magSensor\":\"%s\",\"magXG\":%s,\"magYG\":%s,\"magZG\":%s,\"magDeltaG\":%s,\"rxEnvelopeMv\":%s,\"rxExcessMv\":%s,\"signalPct\":%s,\"anomalyPct\":%s,\"targetHit\":%s,\"mode\":\"%s\",\"profileId\":%u,\"profileName\":\"%s\",\"profileColor\":\"#%06lX\",\"frequency\":%lu,\"txEnabled\":%s,\"dutyPct\":%u,\"digitalGain\":%.2f,\"rxThresholdMv\":%u,\"classifiedProfileId\":%s,\"similarityPct\":%s,\"scanMode\":\"%s\",\"manualScanActive\":%s,\"magBaselineValid\":%s,\"receiverBaselineValid\":%s,\"rxReadingValid\":%s,\"rxAdcSource\":\"%s\",\"ads1256Available\":%s}",
    (unsigned long)++sppSequence, sppDeviceId, FW_VERSION, magSourceName(), magX, magY, magZ, delta,
    rxEnvelope, rxExcess, signal, anomaly, targetLocked ? "true" : "false", modeLabel(currentMode),
    (unsigned)currentProfile, PROFILES[currentProfile].name, (unsigned long)cal.colorRgb,
    (unsigned long)cal.txHz, transmitterEnabled ? "true" : "false", (unsigned)cal.dutyPct,
    rxDigitalGain, (unsigned)cal.rxThresholdMv, classified, similarity, acquisitionModeName(),
    manualScanActive ? "true" : "false", currentMagBaselineValid() ? "true" : "false",
    receiverBaselineValid ? "true" : "false", rxReadingValid ? "true" : "false", rxAdcSourceName(),
    ads1256Available ? "true" : "false");
  if (n > 0 && (size_t)n < sizeof(json)) { SerialBT.write((const uint8_t *)json, (size_t)n); SerialBT.write((uint8_t)'\n'); }
}

bool applySppCommand(char *line) {
  if (!strcmp(line, "PING")) { sendSppState(); return true; }
  if (!strncmp(line, "SET_SCAN_MODE=", 14)) {
    const char *value = line + 14;
    if (!strcmp(value, "STANDARD")) setAcquisitionMode(ACQ_STANDARD);
    else if (!strcmp(value, "MANUAL")) setAcquisitionMode(ACQ_MANUAL_MAG);
    else return false;
    return true;
  }
  if (!strcmp(line, "SCAN_START")) {
    if (acquisitionMode != ACQ_MANUAL_MAG) { setInfo("SELECT MANUAL MAG"); return false; }
    if (magSensorSource == MAG_NONE) { setInfo("NO MAG SENSOR"); return false; }
    if (!currentMagBaselineValid()) { setInfo("MAG ZERO REQUIRED"); return false; }
    if (transmitterEnabled) setTransmitter(false);
    manualScanActive = true;
    setInfo("MANUAL SCAN ACTIVE");
    playToneMs(1240, 70);
    return true;
  }
  if (!strcmp(line, "SCAN_STOP")) {
    manualScanActive = false;
    setInfo("MANUAL SCAN STOP");
    playToneMs(760, 70);
    return true;
  }
  if (!strncmp(line, "SET_GAIN=", 9)) {
    char *end = nullptr;
    const float value = strtof(line + 9, &end);
    if (end == line + 9 || *end != '\0' || !isfinite(value) || value < 0.25f || value > 8.0f) return false;
    rxDigitalGain = value;
    prefs.putFloat("webGain", rxDigitalGain);
    resetClassifierSweep();
    return true;
  }
  if (!strncmp(line, "SET_THRESHOLD=", 14)) {
    char *end = nullptr;
    const long value = strtol(line + 14, &end, 10);
    if (end == line + 14 || *end != '\0' || value < 1 || value > RX_ADC_MAX_MV) return false;
    profileCal[currentProfile].rxThresholdMv = (uint16_t)value;
    char key[8]; snprintf(key, sizeof(key), "c%02u", (unsigned)currentProfile);
    profileCal[currentProfile].schema = 1;
    prefs.putBytes(key, &profileCal[currentProfile], sizeof(ProfileCal));
    resetClassifierSweep();
    return true;
  }
  return false;
}

void serviceSppCommands() {
  uint8_t byteBudget = 96;
  while (SerialBT.available() > 0 && byteBudget-- > 0) {
    const int incoming = SerialBT.read();
    if (incoming < 0) break;
    const char c = (char)incoming;
    if (c == '\r') continue;
    if (c == '\n') {
      if (!sppDiscardUntilNewline && sppCommandLength > 0) {
        sppCommandLine[sppCommandLength] = '\0';
        if (!applySppCommand(sppCommandLine)) SerialBT.println("ERR");
        else if (strcmp(sppCommandLine, "PING")) SerialBT.println("OK");
      }
      sppCommandLength = 0;
      sppDiscardUntilNewline = false;
      continue;
    }
    if (sppDiscardUntilNewline) continue;
    if ((uint8_t)c < 0x20U || (uint8_t)c > 0x7EU) {
      sppDiscardUntilNewline = true;
      sppCommandLength = 0;
      continue;
    }
    if (sppCommandLength + 1 >= sizeof(sppCommandLine)) { sppDiscardUntilNewline = true; sppCommandLength = 0; continue; }
    sppCommandLine[sppCommandLength++] = c;
  }
}

void startBluetoothSpp() {
  snprintf(sppDeviceId, sizeof(sppDeviceId), "%012llX", (unsigned long long)ESP.getEfuseMac());
  bluetoothSppReady = SerialBT.begin("FieldAtlas-v8");
  if (bluetoothSppReady) {
    SerialBT.enableSSP();
    Serial.println("Bluetooth SPP ready: pair with FieldAtlas-v8");
  } else {
    Serial.println("Bluetooth SPP failed to start; receiver scan remains active.");
  }
}

void serviceBluetoothSpp() {
  if (!bluetoothSppReady) return;
  serviceSppCommands();
  const uint32_t now = millis();
  if (SerialBT.hasClient() && (uint32_t)(now - lastSppTelemetryMs) >= 200U) {
    lastSppTelemetryMs = now;
    sendSppState();
  }
}

// ------------------------------- Utility -----------------------------------
void initializeButton(ButtonState &button) {
  pinMode(button.pin, INPUT_PULLUP);
  button.rawDown = false;
  button.stableDown = false;
  button.longHandled = false;
  button.rawChangedAtMs = millis();
}

void updateStatusLed() {
  static uint32_t lastLedUpdate = 0;
  uint32_t now = millis();
  if ((uint32_t)(now - lastLedUpdate) < 100U) return;
  lastLedUpdate = now;
  uint32_t rgb = profileCal[currentProfile].colorRgb;
  uint8_t scale = targetLocked ? 100 : (transmitterEnabled ? 28 : 12);
  uint8_t r = (uint8_t)(((rgb >> 16) & 0xFF) * scale / 100);
  uint8_t g = (uint8_t)(((rgb >> 8) & 0xFF) * scale / 100);
  uint8_t b = (uint8_t)((rgb & 0xFF) * scale / 100);
  statusLed.setPixelColor(0, statusLed.Color(r, g, b));
  statusLed.show();
}

void setup() {
  Serial.begin(115200);
  initializeButton(keyGB);
  initializeButton(keyNext);
  initializeButton(keyPrev);
  initializeButton(keyMode);

  pinMode(PIN_TX_DRIVER, OUTPUT);
  digitalWrite(PIN_TX_DRIVER, LOW); // Keep TX disabled through boot.
  pinMode(PIN_RX_ADC, INPUT);
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_RX_ADC, ADC_11db);

  statusLed.begin();
  statusLed.clear();
  statusLed.show();

  prefs.begin("scanv7", false);
  rxDigitalGain = constrain(prefs.getFloat("webGain", 1.0f), 0.25f, 8.0f);
  loadCalibrations();
  loadMetalSignatures();
  bx0 = prefs.getFloat("bx", 0.0f);
  by0 = prefs.getFloat("by", 0.0f);
  bz0 = prefs.getFloat("bz", 0.0f);
  magneticBaselineValid = prefs.getBool("mbok", false);
  rxBaselineMv = profileCal[currentProfile].rxBaselineMv;
  receiverBaselineValid = profileCal[currentProfile].rxBaselineValid != 0;
  loadSavedReading(currentProfile);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(100000UL);
  lcdAvailable = i2cPresent(LCD_I2C_ADDR);
  if (lcdAvailable) { lcd.init(); lcd.backlight(); lcd.clear(); }
  oledAvailable = i2cPresent(OLED_I2C_ADDR);
  if (oledAvailable) {
    oled.setI2CAddress((uint8_t)(OLED_I2C_ADDR << 1));
    oled.begin();
  }
  mmc5983Available = i2cPresent(MMC5983_ADDR);
  if (mmc5983Available) initMMC5983();

  // RM3100 and ADS1256 share SCK/MOSI/MISO with independent chip selects.
  // The write-only TFT driver is separately instantiated by LovyanGFX.
  pinMode(PIN_ADS1256_CS, OUTPUT); digitalWrite(PIN_ADS1256_CS, HIGH);
  pinMode(PIN_RM3100_CS, OUTPUT); digitalWrite(PIN_RM3100_CS, HIGH);
  SPI.begin(PIN_TFT_SCK, PIN_SPI_MISO, PIN_TFT_MOSI, PIN_TFT_CS);
  ads1256Available = initADS1256();
  Serial.printf("RX ADC source: %s\n", rxAdcSourceName());
  bool rm3100Configured = initRM3100();
  float probeX, probeY, probeZ;
  rm3100Available = rm3100Configured && readRM3100Gauss(probeX, probeY, probeZ);
  if (rm3100Available) magSensorSource = MAG_RM3100_SPI;
  else if (mmc5983Available && readMMC5983Gauss(probeX, probeY, probeZ)) magSensorSource = MAG_MMC5983MA;
  else magSensorSource = MAG_NONE;
  rmBx0 = prefs.getFloat("rbx", 0.0f); rmBy0 = prefs.getFloat("rby", 0.0f); rmBz0 = prefs.getFloat("rbz", 0.0f);
  rmBaselineValid = prefs.getBool("rbok", false);
  magneticBaselineValid = magneticBaselineValid && (magSensorSource == MAG_MMC5983MA);
  if (magSensorSource == MAG_RM3100_SPI) magneticBaselineValid = rmBaselineValid;

  // Old GPIO34 baselines/signatures are not comparable to ADS1256 millivolts.
  const uint8_t rxSourceSchema = ads1256Available ? 2 : 1;
  const uint8_t priorRxSourceSchema = prefs.getUChar("rxAdcSrc", 0);
  // v8.0.2 baselines are known GPIO34 readings: preserve them if fallback
  // remains in use, but never reuse them after switching to ADS1256. A source
  // change in either direction also invalidates learned RX signatures.
  const bool mustInvalidateRxCal =
      (priorRxSourceSchema == 0 && ads1256Available) ||
      (priorRxSourceSchema != 0 && priorRxSourceSchema != rxSourceSchema);
  if (mustInvalidateRxCal) {
    for (uint8_t i = 0; i < NUM_PROFILES; i++) {
      profileCal[i].rxBaselineValid = 0;
      char key[8]; snprintf(key, sizeof(key), "c%02u", (unsigned)i);
      prefs.putBytes(key, &profileCal[i], sizeof(ProfileCal));
    }
    receiverBaselineValid = false;
    clearMetalSignatures();
  }
  prefs.putUChar("rxAdcSrc", rxSourceSchema);
  receiverBaselineValid = profileCal[currentProfile].rxBaselineValid != 0;

  tft.setColorDepth(16);
  tft.init();
  tft.setRotation(0); // Native panel orientation; module-specific mounting may require 1-3.
  Serial.printf("Magnetic sensor: %s; TFT: %s %dx%d\n", magSourceName(), TFT_DRIVER_NAME, tft.width(), tft.height());
  tft.fillScreen(C_BLACK);

  // Welcome/boot splash remains visible while PWM and baseline startup finish.
  const uint32_t splashStartedMs = millis();
  if (lcdAvailable) {
    writeTextLine(0, "WELCOME TO");
    writeTextLine(1, SCANNER_NAME);
    writeTextLine(2, "Starting sensors...");
    writeTextLine(3, "Please wait");
  }
  tft.drawCircle(tft.width() / 2, tft.height() / 2, (int16_t)(118 * dashboardScale()), C_DARK);
  tft.drawCircle(tft.width() / 2, tft.height() / 2, (int16_t)(116 * dashboardScale()), C_DARK);
  drawCentered("WELCOME TO", 72, 1, C_CYAN);
  drawCentered(SCANNER_NAME, 96, 2, C_WHITE);
  drawCentered("BOOTING...", 132, 2, C_GREEN);
  drawCentered(FW_VERSION, 164, 1, C_GRAY);
  if (oledAvailable) {
    oled.firstPage();
    do {
      oled.setFont(u8g2_font_6x10_tf);
      oled.drawStr(0, 16, "WELCOME TO");
      oled.drawStr(0, 31, SCANNER_NAME);
      oled.drawStr(0, 48, "BOOTING...");
    } while (oled.nextPage());
  }

  txPwmReady = ledcAttachChannel(PIN_TX_DRIVER, profileCal[currentProfile].txHz,
                                 PWM_BITS, TX_LEDC_CHANNEL);
  if (txPwmReady) ledcWrite(PIN_TX_DRIVER, 0);
  buzzerPwmReady = ledcAttachChannel(PIN_BUZZER, 1000, PWM_BITS, BUZZER_LEDC_CHANNEL);
  if (buzzerPwmReady) ledcWrite(PIN_BUZZER, 0);
  transmitterEnabled = false;
  setInfo(magSensorSource == MAG_NONE ? "NO MAG - RX SCAN" : "READY - TX OFF");
  startBluetoothSpp();

  for (uint8_t i = 0; i < WAVE_LEN; i++) rxTrend[i] = 198;
  if (!magneticBaselineValid) performGroundBalance();
  lastButtonActionMs = millis();
  const uint32_t splashElapsedMs = millis() - splashStartedMs;
  if (splashElapsedMs < 1600U) delay(1600U - splashElapsedMs);
}

void loop() {
  serviceBuzzer();
  handleButtons();
  updateSensors();
  serviceBluetoothSpp();
  drawMainTft();
  drawLcd();
  drawOled();
  updateStatusLed();
  delay(4);
}

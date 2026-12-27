// Water quality monitor (ESP32).
// Reads the sensors, runs the automated test sequence and serves a control
// and calibration page on port 80.
#include <WiFi.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Preferences.h>
#include <WebServer.h>
#include <PubSubClient.h>

// ---- WiFi settings: edit these for your network ----
const char* ssid = "HUAWEI-z3UH";
const char* password = "NargatanFMLY";

// ================= RABBITMQ CONFIGURATION =================
const char* MQTT_SERVER = "192.168.0.148";   // Server IP address: edit only this
const int MQTT_PORT = 1883;

const char* MQTT_USERNAME = "rabbitmq";
const char* MQTT_PASSWORD = "rabbitmq";
const char* MQTT_TOPIC = "crab/sensor";

// ================= OBJECTS =================
WebServer espServer(80);
Preferences preferences;
WiFiClient espClient;
PubSubClient mqttClient(espClient);

const unsigned long PUBLISH_INTERVAL = 2000;  // ms between RabbitMQ messages
unsigned long previousMillis = 0;
const unsigned long RECONNECT_INTERVAL = 5000;  // ms between connection attempts
unsigned long last_reconnect = 0;

// ---- Pins ----
// Relays are active LOW: LOW turns them on.
#define RELAY_SENSOR1 27
#define RELAY_SENSOR2 14
#define RELAY_SENSOR3 13
#define RELAY_WATER_PUMP 12
#define RELAY_SOLENOID 33

// Sensor inputs
#define DO_PIN 32
#define PH_PIN 35
#define TDS_PIN 34
#define TURBIDITY_PIN 36
#define ONE_WIRE_BUS 5
#define TRIG_PIN 18
#define ECHO_PIN 19
#define WATER_DETECT_PIN 39

OneWire oneWire(ONE_WIRE_BUS);
DallasTemperature ds18b20(&oneWire);

// Latest readings. The *_ok flags show whether each sensor is responding.
struct {
  float do_value = 0.0;
  float temperature = 0.0;
  float ph_value = 0.0;
  float tds_value = 0.0;
  float turbidity = 0.0;
  float alkalinity_est = -1.0;
  float water_level_cm = 0.0;
  bool water_detected = false;

  bool do_ok = false;
  bool ph_ok = false;
  bool tds_ok = false;
  bool turbidity_ok = false;
  bool temp_ok = false;
  bool waterlevel_ok = false;
} sensors;

// ---- Calibration data ----
// Raw ADC values captured at known reference points, saved in flash.
// The *_state enums track which calibration step is waiting.
float do_zero_raw = 0.0, do_100_raw = 0.0;
bool do_calibrated = false;
unsigned long last_do_print = 0;
bool do_cal_printing = false;
enum DOCalState { DO_IDLE, DO_WAITING_ZERO, DO_WAITING_100 };
DOCalState do_cal_state = DO_IDLE;

float ph_zero_raw = 0.0, ph_slope_raw = 0.0;
bool ph_calibrated = false;
unsigned long last_ph_print = 0;
bool ph_cal_printing = false;
enum PHCalState { PH_IDLE, PH_WAITING_6_86, PH_WAITING_4_01 };
PHCalState ph_cal_state = PH_IDLE;

float tds_15ppt_raw = 0.0, tds_25ppt_raw = 0.0;
bool tds_calibrated = false;
unsigned long last_tds_print = 0;
bool tds_cal_printing = false;
enum TDSCalState { TDS_IDLE, TDS_WAITING_15PPT, TDS_WAITING_25PPT };
TDSCalState tds_cal_state = TDS_IDLE;

float turbidity_zero_raw = 0.0, turbidity_1000_raw = 0.0;
bool turbidity_calibrated = false;
unsigned long last_turb_print = 0;
bool turb_cal_printing = false;
enum TurbCalState { TURB_IDLE, TURB_WAITING_ZERO, TURB_WAITING_1000 };
TurbCalState turb_cal_state = TURB_IDLE;

// Tank distances (cm) and drain time (seconds)
float empty_dist = 0.0, full_dist = 0.0;
bool empty_cal = false, full_cal = false;
int solenoid_time = 10;
int fill_level = 1000;  // raw ADC value where filling stops
int water_raw = 0;      // latest raw reading from the sensor on GPIO 39

// ---- Test sequence ----
// Steps run in this order.
enum TestState {
  IDLE, SENSOR_RELAY_ON, PUMP_ON, WAIT_WATER, STABILIZE, RECORD, SENSOR_RELAY_OFF, SOLENOID_ON, DONE
};
TestState state = IDLE;
unsigned long state_start = 0;

// ---- ADC conversion ----
// DIV_RATIO undoes the voltage divider on the analog inputs.
const float ADC_REF = 3.9;
const float ADC_MAX = 4095.0;
const float DIV_RATIO = 2.0;
const float PH_NEUTRAL = 2.5;
const float PH_SLOPE_VAL = 0.18;

// Timing and one-time status flags
unsigned long last_temp_read = 0;
bool temp_waiting = false;
bool status_printed = false;

// NOTE!: DONT EDIT THIS
// ================= 2. RABBITMQ CONNECTION =================
void connectRabbitMQ() {
  while (!mqttClient.connected()) {
    Serial.println("Connecting to RabbitMQ...");

    if (mqttClient.connect(
      "NODEMCU_CRAB_WATER_SENSORS",
      MQTT_USERNAME,
      MQTT_PASSWORD
    )) {
      Serial.println("RabbitMQ Connected!");
    } else {
      Serial.print("Connection Failed. State: ");
      Serial.println(mqttClient.state());
    }
  }
}

// NOTE!: DONT EDIT THIS, Follow what the parameters needed!
// ================= 4. RABBITMQ SENDING =================
void rabbitMQSending(
  float temperature,
  float ph,
  float salinity,
  float ammonia,
  float turbidity,
  float dissolvedOxygen
) {
  char payload[350];

  snprintf(
    payload,
    sizeof(payload),
    "{\"temperature\":%.2f,\"ph\":%.2f,\"salinity\":%.2f,\"ammonia\":%.3f,\"turbidity\":%.2f,\"dissolved_oxygen\":%.2f}",
    temperature,
    ph,
    salinity,
    ammonia,
    turbidity,
    dissolvedOxygen
  );

  Serial.printf(
    "==============================\n"
    "Temperature: %.2f C\n"
    "pH: %.2f\n"
    "Salinity: %.2f ppt\n"
    "Ammonia: %.3f mg/L\n"
    "Turbidity: %.2f NTU\n"
    "Dissolved Oxygen: %.2f mg/L\n"
    "Publishing: %s\n",
    temperature,
    ph,
    salinity,
    ammonia,
    turbidity,
    dissolvedOxygen,
    payload
  );

  if (mqttClient.publish(MQTT_TOPIC, payload)) {
    Serial.println("RabbitMQ: Message Sent!");
  } else {
    Serial.println("RabbitMQ: Publish Failed!");
  }
}

// Declared early because they are used before they are defined
void allSensorRelays(bool on);
void setRelay(int relay, bool on);

// Reads the water sensor (average of 5) and compares it with the fill level
void readWaterSensor() {
  long sum = 0;
  for (int i = 0; i < 5; i++) sum += analogRead(WATER_DETECT_PIN);
  water_raw = sum / 5;
  sensors.water_detected = water_raw >= fill_level;
}

// Logs an action with its time in milliseconds
void printAction(const char* action) {
  Serial.printf("[ACTION] %s at %lu ms\n", action, millis());
}

// Prints a banner for one step of the test sequence
void printTestStep(int step, const char* description) {
  Serial.printf("\n========================================\n");
  Serial.printf("📍 TEST STEP %d: %s\n", step, description);
  Serial.printf("⏱️  Time: %lu ms\n", millis());
  Serial.printf("========================================\n\n");
}

// Oxygen (mg/L) that air-saturated water holds at this temperature
float getSaturatedDO(float tempC) {
  return 14.6 - (0.394 * tempC) + (0.00714 * tempC * tempC);
}

// Converts a raw reading to pH.
// Uncalibrated readings use a fixed default slope.
float adcToPH(int adc, float tempC) {
  float voltage = (adc * ADC_REF / ADC_MAX) * DIV_RATIO;
  if (!ph_calibrated || ph_slope_raw <= ph_zero_raw) {
    return (PH_NEUTRAL - voltage) / PH_SLOPE_VAL;
  }
  float kelvin = 273.15 + tempC;
  float current_slope = 0.1984 * kelvin / 1000.0;
  float intercept = PH_NEUTRAL + (current_slope * 7.0);
  float ph = (intercept - voltage) / current_slope;
  return constrain(ph, 0.0, 14.0);
}

// Converts a raw reading to TDS in ppm, using the 15 and 25 ppt points
float adcToTDS(int adc, float tempC) {
  if (!tds_calibrated || tds_25ppt_raw <= tds_15ppt_raw) {
    float voltage = (adc * ADC_REF / ADC_MAX) * DIV_RATIO;
    return (1.0 * voltage) * 1000;
  }
  float tds_raw = 15000.0 + (adc - tds_15ppt_raw) * (25000.0 - 15000.0) / (tds_25ppt_raw - tds_15ppt_raw);
  return constrain(tds_raw, 0.0, 50000.0);
}

// Alkalinity is an ESTIMATE (mg/L as CaCO3), not a measurement. It assumes
// brackish water that behaves like diluted seawater. To tune it, set
// ALK_PER_TDS = alkalinity test kit result / TDS reading.
const float ALK_PER_TDS = 115.0 / 35000.0;

// Returns -1 when the inputs it needs are not reliable
float estimateAlkalinity() {
  if (!sensors.tds_ok || !sensors.ph_ok || !sensors.temp_ok || !tds_calibrated) return -1.0;
  if (sensors.ph_value <= 4.5) return 0.0;
  return sensors.tds_value * ALK_PER_TDS;
}

// ---- DO calibration: zero oxygen, then open air ----
void startDOCalibration() {
  do_cal_state = DO_WAITING_ZERO;
  do_cal_printing = true;
  Serial.println("\n╔════════════════════════════════════════╗");
  Serial.println("║     DO CALIBRATION STARTED            ║");
  Serial.println("╚════════════════════════════════════════╝");
  Serial.println("Step 1: Place sensor in ZERO OXYGEN solution");
}

// Step 1: averages 10 readings in the zero-oxygen solution
void setDOZeroPoint() {
  if (do_cal_state != DO_WAITING_ZERO) return;
  float sum = 0;
  for (int i = 0; i < 10; i++) { sum += analogRead(DO_PIN); delay(50); }
  do_zero_raw = sum / 10.0;
  Serial.printf("Zero point saved! ADC = %.2f\n", do_zero_raw);
  Serial.println("Step 2: Place sensor in OPEN AIR for 100% point");
  do_cal_state = DO_WAITING_100;
}

// Step 2: averages 10 readings in open air, then saves both points
void setDO100Point() {
  if (do_cal_state != DO_WAITING_100) return;
  float sum = 0;
  for (int i = 0; i < 10; i++) { sum += analogRead(DO_PIN); delay(50); }
  do_100_raw = sum / 10.0;
  do_calibrated = true;
  preferences.putFloat("do_zero_raw", do_zero_raw);
  preferences.putFloat("do_100_raw", do_100_raw);
  preferences.putBool("do_calibrated", true);
  Serial.println("DO CALIBRATION COMPLETE!");
  do_cal_state = DO_IDLE;
  do_cal_printing = false;
}

// Goes back to the uncalibrated formula
void resetDOCalibration() {
  do_calibrated = false;
  do_cal_printing = false;
  preferences.putBool("do_calibrated", false);
  Serial.println("DO calibration reset");
}

// ---- pH calibration: 6.86 buffer, then 4.01 buffer ----
void startPHCalibration() {
  ph_cal_state = PH_WAITING_6_86;
  ph_cal_printing = true;
  Serial.println("\n╔════════════════════════════════════════╗");
  Serial.println("║     pH CALIBRATION STARTED            ║");
  Serial.println("╚════════════════════════════════════════╝");
  Serial.println("Step 1: Place sensor in pH 6.86 buffer solution");
}

// Step 1: stores the pH 6.86 reading
void setPH_6_86_Point() {
  if (ph_cal_state != PH_WAITING_6_86) return;
  float sum = 0;
  for (int i = 0; i < 10; i++) { sum += analogRead(PH_PIN); delay(50); }
  ph_zero_raw = sum / 10.0;
  Serial.printf("pH 6.86 point saved! ADC = %.2f\n", ph_zero_raw);
  Serial.println("Step 2: Place sensor in pH 4.01 buffer solution");
  ph_cal_state = PH_WAITING_4_01;
}

// Step 2: stores the pH 4.01 reading and saves both points
void setPH_4_01_Point() {
  if (ph_cal_state != PH_WAITING_4_01) return;
  float sum = 0;
  for (int i = 0; i < 10; i++) { sum += analogRead(PH_PIN); delay(50); }
  ph_slope_raw = sum / 10.0;
  ph_calibrated = true;
  preferences.putFloat("ph_zero_raw", ph_zero_raw);
  preferences.putFloat("ph_slope_raw", ph_slope_raw);
  preferences.putBool("ph_calibrated", true);
  Serial.println("pH CALIBRATION COMPLETE!");
  ph_cal_state = PH_IDLE;
  ph_cal_printing = false;
}

// Marks pH as uncalibrated
void resetPHCalibration() {
  ph_calibrated = false;
  ph_cal_printing = false;
  preferences.putBool("ph_calibrated", false);
  Serial.println("pH calibration reset");
}

// ---- TDS calibration: 15 ppt, then 25 ppt ----
void startTDSCalibration() {
  tds_cal_state = TDS_WAITING_15PPT;
  tds_cal_printing = true;
  Serial.println("\n╔════════════════════════════════════════╗");
  Serial.println("║     TDS CALIBRATION STARTED           ║");
  Serial.println("╚════════════════════════════════════════╝");
  Serial.println("Step 1: Place sensor in 15 ppt (15000 ppm) solution");
}

// Step 1: stores the 15 ppt reading
void setTDS_15PPT_Point() {
  if (tds_cal_state != TDS_WAITING_15PPT) return;
  float sum = 0;
  for (int i = 0; i < 10; i++) { sum += analogRead(TDS_PIN); delay(50); }
  tds_15ppt_raw = sum / 10.0;
  Serial.printf("TDS 15ppt point saved! ADC = %.2f\n", tds_15ppt_raw);
  Serial.println("Step 2: Place sensor in 25 ppt (25000 ppm) solution");
  tds_cal_state = TDS_WAITING_25PPT;
}

// Step 2: stores the 25 ppt reading and saves both points
void setTDS_25PPT_Point() {
  if (tds_cal_state != TDS_WAITING_25PPT) return;
  float sum = 0;
  for (int i = 0; i < 10; i++) { sum += analogRead(TDS_PIN); delay(50); }
  tds_25ppt_raw = sum / 10.0;
  tds_calibrated = true;
  preferences.putFloat("tds_15ppt_raw", tds_15ppt_raw);
  preferences.putFloat("tds_25ppt_raw", tds_25ppt_raw);
  preferences.putBool("tds_calibrated", true);
  Serial.println("TDS CALIBRATION COMPLETE!");
  tds_cal_state = TDS_IDLE;
  tds_cal_printing = false;
}

// Marks TDS as uncalibrated
void resetTDSCalibration() {
  tds_calibrated = false;
  tds_cal_printing = false;
  preferences.putBool("tds_calibrated", false);
  Serial.println("TDS calibration reset");
}

// ---- Turbidity calibration: 0 NTU, then 1000 NTU ----
void startTurbidityCalibration() {
  turb_cal_state = TURB_WAITING_ZERO;
  turb_cal_printing = true;
  Serial.println("\n╔════════════════════════════════════════╗");
  Serial.println("║     TURBIDITY CALIBRATION STARTED     ║");
  Serial.println("╚════════════════════════════════════════╝");
  Serial.println("Step 1: Place sensor in DISTILLED WATER (0 NTU)");
}

// Step 1: stores the distilled water reading
void setTurbidityZeroPoint() {
  if (turb_cal_state != TURB_WAITING_ZERO) return;
  float sum = 0;
  for (int i = 0; i < 10; i++) { sum += analogRead(TURBIDITY_PIN); delay(50); }
  turbidity_zero_raw = sum / 10.0;
  Serial.printf("0 NTU point saved! ADC = %.2f\n", turbidity_zero_raw);
  Serial.println("Step 2: Place sensor in 1000 NTU standard solution");
  turb_cal_state = TURB_WAITING_1000;
}

// Step 2: stores the 1000 NTU reading and saves both points
void setTurbidity1000Point() {
  if (turb_cal_state != TURB_WAITING_1000) return;
  float sum = 0;
  for (int i = 0; i < 10; i++) { sum += analogRead(TURBIDITY_PIN); delay(50); }
  turbidity_1000_raw = sum / 10.0;
  turbidity_calibrated = true;
  preferences.putFloat("turbidity_zero_raw", turbidity_zero_raw);
  preferences.putFloat("turbidity_1000_raw", turbidity_1000_raw);
  preferences.putBool("turbidity_calibrated", true);
  Serial.println("TURBIDITY CALIBRATION COMPLETE!");
  turb_cal_state = TURB_IDLE;
  turb_cal_printing = false;
}

// Marks turbidity as uncalibrated
void resetTurbidityCalibration() {
  turbidity_calibrated = false;
  turb_cal_printing = false;
  preferences.putBool("turbidity_calibrated", false);
  Serial.println("Turbidity calibration reset");
}

// ---- Sensor readings (return 0 when the sensor is not connected) ----
// Dissolved oxygen in mg/L
float readDO() {
  if (!sensors.do_ok) return 0.0;
  int adc = analogRead(DO_PIN);
  if (do_calibrated && sensors.temp_ok && do_100_raw > do_zero_raw) {
    float saturated = getSaturatedDO(sensors.temperature);
    return constrain((adc - do_zero_raw) / (do_100_raw - do_zero_raw) * saturated, 0.0, 20.0);
  }
  return (adc * ADC_REF / ADC_MAX * DIV_RATIO / 5.0) * 20.0;
}

// pH; readings at the ADC limits mark the probe as disconnected
float readPH() {
  if (!sensors.ph_ok) return 0.0;
  int adc = analogRead(PH_PIN);
  if (adc <= 10 || adc >= 4090) { sensors.ph_ok = false; return 0.0; }
  return sensors.temp_ok ? adcToPH(adc, sensors.temperature) : (PH_NEUTRAL - (adc * ADC_REF / ADC_MAX * DIV_RATIO)) / PH_SLOPE_VAL;
}

// TDS in ppm
float readTDS() {
  if (!sensors.tds_ok) return 0.0;
  int adc = analogRead(TDS_PIN);
  return sensors.temp_ok ? adcToTDS(adc, sensors.temperature) : (adc * ADC_REF / ADC_MAX * DIV_RATIO) * 1000;
}

// Turbidity in NTU
float readTurbidity() {
  if (!sensors.turbidity_ok) return 0.0;
  int adc = analogRead(TURBIDITY_PIN);
  if (turbidity_calibrated && turbidity_1000_raw > turbidity_zero_raw) {
    return constrain((adc - turbidity_zero_raw) / (turbidity_1000_raw - turbidity_zero_raw) * 1000.0, 0.0, 4000.0);
  }
  return constrain(5000 - ((adc * ADC_REF / ADC_MAX * DIV_RATIO) * 1125), 0.0, 4000.0);
}

// Distance to the water surface in cm (0 means no valid echo)
float readUltrasonic() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  long duration = pulseIn(ECHO_PIN, HIGH, 30000);
  if (duration == 0) return 0.0;
  float dist = duration * 0.0343 / 2;
  return (dist > 0 && dist < 500) ? dist : 0.0;
}

// Tank fill level, from the saved empty and full distances
float getWaterPercent() {
  if (!empty_cal || !full_cal) return 0.0;
  float depth = empty_dist - sensors.water_level_cm;
  float total = empty_dist - full_dist;
  return total <= 0 ? 0.0 : constrain((depth / total) * 100.0, 0.0, 100.0);
}

// Updates the *_ok flags and prints a status report once
void checkConnections() {
  sensors.do_ok = (analogRead(DO_PIN) > 10 && analogRead(DO_PIN) < 4090);
  sensors.ph_ok = (analogRead(PH_PIN) > 10 && analogRead(PH_PIN) < 4090);
  sensors.tds_ok = (analogRead(TDS_PIN) > 10 && analogRead(TDS_PIN) < 4090);
  sensors.turbidity_ok = (analogRead(TURBIDITY_PIN) > 10 && analogRead(TURBIDITY_PIN) < 4090);
  sensors.temp_ok = (ds18b20.getDeviceCount() > 0);
  float test = readUltrasonic();
  sensors.waterlevel_ok = (test > 0 && test < 500);
  readWaterSensor();

  if (!status_printed) {
    Serial.println("\n[STATUS] Sensor Connection Check:");
    Serial.printf("  DO Sensor: %s\n", sensors.do_ok ? "Connected" : "Not Connected");
    Serial.printf("  pH Sensor: %s\n", sensors.ph_ok ? "Connected" : "Not Connected");
    Serial.printf("  TDS Sensor: %s\n", sensors.tds_ok ? "Connected" : "Not Connected");
    Serial.printf("  Turbidity Sensor: %s\n", sensors.turbidity_ok ? "Connected" : "Not Connected");
    Serial.printf("  Temperature: %s\n", sensors.temp_ok ? "Connected" : "Not Connected");
    status_printed = true;
  }
}

// Prints one reading, or "--" when the sensor is not available
void printReading(const char* name, bool ok, float value, int decimals, const char* unit) {
  Serial.printf("  %s: %s %s\n", name, ok ? String(value, decimals).c_str() : "--", unit);
}

// Prints all readings to the Serial Monitor
void printReadings() {
  printReading("DO", sensors.do_ok, sensors.do_value, 2, "mg/L");
  printReading("Temperature", sensors.temp_ok, sensors.temperature, 2, "C");
  printReading("pH", sensors.ph_ok, sensors.ph_value, 2, "");
  printReading("TDS", sensors.tds_ok, sensors.tds_value, 0, "ppm");
  printReading("Turbidity", sensors.turbidity_ok, sensors.turbidity, 0, "NTU");
  printReading("Alkalinity (estimate)", sensors.alkalinity_est >= 0, sensors.alkalinity_est, 1, "mg/L");
  printReading("Water level distance", sensors.waterlevel_ok, sensors.water_level_cm, 1, "cm");
  printReading("Tank level", sensors.waterlevel_ok && empty_cal && full_cal, getWaterPercent(), 1, "%");
}

// Switches relay 1-5 (1-3 sensor power, 4 water pump, 5 drain solenoid)
void setRelay(int relay, bool on) {
  int pin;
  switch(relay) {
    case 1: pin = RELAY_SENSOR1; break;
    case 2: pin = RELAY_SENSOR2; break;
    case 3: pin = RELAY_SENSOR3; break;
    case 4: pin = RELAY_WATER_PUMP; break;
    case 5: pin = RELAY_SOLENOID; break;
    default: return;
  }
  digitalWrite(pin, on ? LOW : HIGH);
  char msg[50];
  sprintf(msg, "Relay %d: %s", relay, on ? "ON" : "OFF");
  printAction(msg);
}

// Switches power for all sensors
void allSensorRelays(bool on) {
  setRelay(1, on);
  setRelay(2, on);
  setRelay(3, on);
}

// ---- Manual fill and drain (for testing) ----
// Both stop by themselves. Not allowed while a test is running.
enum ManualMode { MANUAL_OFF, MANUAL_FILL, MANUAL_DRAIN };
ManualMode manual_mode = MANUAL_OFF;
unsigned long manual_start = 0;
const unsigned long MAX_FILL_MS = 30000;

// Closes the pump and the drain valve
void stopManual() {
  if (manual_mode == MANUAL_OFF) return;
  setRelay(4, false);
  setRelay(5, false);
  manual_mode = MANUAL_OFF;
}

// Starts filling or draining and returns a message for the page
const char* startManual(int mode) {
  if (state != IDLE) return "A test is running. Cancel it first.";
  if (mode == MANUAL_FILL && sensors.water_detected) return "Water is already detected.";
  stopManual();
  setRelay(4, false);
  setRelay(5, false);
  setRelay(mode == MANUAL_FILL ? 4 : 5, true);
  manual_mode = (ManualMode)mode;
  manual_start = millis();
  return mode == MANUAL_FILL ? "Filling" : "Draining";
}

// Automatic stop: water reached or time limit
void updateManual() {
  unsigned long elapsed = millis() - manual_start;
  if (manual_mode == MANUAL_FILL && (sensors.water_detected || elapsed >= MAX_FILL_MS)) stopManual();
  if (manual_mode == MANUAL_DRAIN && elapsed >= (unsigned long)solenoid_time * 1000) stopManual();
}

// Starts the sequence if nothing is already running
void startTest() {
  if (state != IDLE) {
    Serial.println("Test already running!");
    return;
  }
  Serial.println("\n╔════════════════════════════════════════╗");
  Serial.println("║     TEST SEQUENCE STARTED             ║");
  Serial.println("╚════════════════════════════════════════╝\n");
  stopManual();
  state = SENSOR_RELAY_ON;
  state_start = millis();
}

// Stops all relays and returns to IDLE
void cancelTest() {
    if (state != IDLE) {
        Serial.println("\n╔════════════════════════════════════════╗");
        Serial.println("║     TEST CANCELLED BY USER            ║");
        Serial.println("╚════════════════════════════════════════╝\n");

        allSensorRelays(false);
        setRelay(4, false);
        setRelay(5, false);

        state = IDLE;

        Serial.println("✅ All systems stopped. Test cancelled.");
    } else {
        Serial.println("No active test to cancel.");
    }
}

// Advances the sequence without blocking; called every 50 ms from loop()
void updateTestMachine() {
  if (state == IDLE) return;

  switch(state) {
    case SENSOR_RELAY_ON:
      if (millis() - state_start > 500) {
        printTestStep(1, "Turn ON Relay 1,2,3 (Sensors Power)");
        allSensorRelays(true);
        state = PUMP_ON;
        state_start = millis();
      }
      break;

    case PUMP_ON:
      if (millis() - state_start > 500) {
        printTestStep(2, "Turn ON Water Pump Relay");
        setRelay(4, true);
        state = WAIT_WATER;
        state_start = millis();
      }
      break;

    case WAIT_WATER:
      if (millis() - state_start == 0) {
        Serial.println("\n🔄 STEP 3: Water detection sensor monitoring...");
      }
      if (sensors.water_detected) {
        Serial.println("\n✅ Water detected successfully!");
        setRelay(4, false);
        printTestStep(4, "Turn OFF Water Pump Relay");
        state = STABILIZE;
        state_start = millis();
        Serial.println("\n⏳ STEP 5: Waiting 10 minutes for sensor stabilization...");
      } else if (millis() - state_start > 30000) {
        Serial.println("\n⚠️ WARNING: No water detected after 30 seconds!");
        Serial.println("Continuing test sequence without water...");
        setRelay(4, false);
        printTestStep(4, "Turn OFF Water Pump Relay (No water detected)");
        state = STABILIZE;
        state_start = millis();
        Serial.println("\n⏳ STEP 5: Waiting 10 minutes for sensor stabilization...");
      } else if ((millis() - state_start) % 5000 == 0 && (millis() - state_start) > 0) {
        Serial.printf("   ⏳ Waiting for water... (%lu seconds elapsed)\n", (millis() - state_start)/1000);
      }
      break;

    case STABILIZE:
      if (millis() - state_start >= 600000) {
        printTestStep(6, "Record ALL sensor readings");
        state = RECORD;
        state_start = millis();
      } else {
        int elapsed_min = (millis() - state_start) / 60000;
        if (elapsed_min > 0 && (millis() - state_start) % 60000 < 100) {
          Serial.printf("   ⏳ Stabilization: %d minute(s) elapsed / 10 minutes\n", elapsed_min);
        }
      }
      break;

    case RECORD:
      Serial.println("\n📊 Recording sensor data...");
      printReadings();
      printTestStep(7, "Readings printed to Serial Monitor");
      state = SENSOR_RELAY_OFF;
      state_start = millis();
      break;

    case SENSOR_RELAY_OFF:
      if (millis() - state_start > 500) {
        printTestStep(8, "Turn OFF Relay 1,2,3 (Sensors Power)");
        allSensorRelays(false);
        state = SOLENOID_ON;
        state_start = millis();
      }
      break;

    case SOLENOID_ON:
      printTestStep(9, "Turn ON Solenoid Valve Relay (drain water)");
      setRelay(5, true);
      state = DONE;
      state_start = millis();
      printTestStep(10, "Wait for configured time");
      Serial.printf("   ⏱️  Solenoid ON for %d seconds\n", solenoid_time);
      break;

    case DONE:
      if (millis() - state_start >= (unsigned long)solenoid_time * 1000) {
        printTestStep(11, "Turn OFF Solenoid Valve Relay");
        setRelay(5, false);
        state = IDLE;
        Serial.println("\n╔════════════════════════════════════════╗");
        Serial.println("║     TEST SEQUENCE COMPLETE!          ║");
        Serial.println("╚════════════════════════════════════════╝\n");
      }
      break;
  }
}

// Refreshes all readings; also prints live values during calibration
void updateSensors() {
  sensors.do_value = readDO();
  sensors.ph_value = readPH();
  sensors.tds_value = readTDS();
  sensors.turbidity = readTurbidity();
  sensors.alkalinity_est = estimateAlkalinity();

  if (sensors.waterlevel_ok) {
    sensors.water_level_cm = readUltrasonic();
  }
  readWaterSensor();

  if (sensors.temp_ok) {
    if (!temp_waiting || (millis() - last_temp_read > 750)) {
      sensors.temperature = ds18b20.getTempCByIndex(0);
      ds18b20.requestTemperatures();
      last_temp_read = millis();
      temp_waiting = true;
    }
  }

  unsigned long now = millis();

  if (do_cal_printing && do_cal_state != DO_IDLE && (now - last_do_print > 1000)) {
    int adc = analogRead(DO_PIN);
    Serial.printf("📊 DO | ADC: %4d | DO: %.2f mg/L\n", adc, sensors.do_value);
    last_do_print = now;
  }

  if (ph_cal_printing && ph_cal_state != PH_IDLE && (now - last_ph_print > 1000)) {
    int adc = analogRead(PH_PIN);
    Serial.printf("📊 pH | ADC: %4d | pH: %.2f\n", adc, sensors.ph_value);
    last_ph_print = now;
  }

  if (tds_cal_printing && tds_cal_state != TDS_IDLE && (now - last_tds_print > 1000)) {
    int adc = analogRead(TDS_PIN);
    Serial.printf("📊 TDS | ADC: %4d | TDS: %.0f ppm\n", adc, sensors.tds_value);
    last_tds_print = now;
  }

  if (turb_cal_printing && turb_cal_state != TURB_IDLE && (now - last_turb_print > 1000)) {
    int adc = analogRead(TURBIDITY_PIN);
    Serial.printf("📊 Turbidity | ADC: %4d | NTU: %.0f\n", adc, sensors.turbidity);
    last_turb_print = now;
  }
}

// ---- Calibration web page (runs on the ESP32 itself) ----
const char PANEL_HTML[] PROGMEM = R"html(<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Water tank control</title>
<style>
body{font-family:system-ui,sans-serif;background:#eef4f5;color:#12333b;max-width:560px;margin:0 auto;padding:16px}
h1{font-size:22px}h2{font-size:16px;margin:0 0 10px}
section{background:#fff;border:1px solid #cfe0e3;border-radius:12px;padding:16px;margin-bottom:14px}
button{font:inherit;padding:9px 14px;margin:3px;border:1px solid #0b7285;border-radius:8px;background:#fff;color:#0b7285;cursor:pointer}
button.main{background:#0b7285;color:#fff;flex:1;padding:14px}button.stop{border-color:#b02a37;color:#b02a37;flex:1}
input{font:inherit;width:6em;padding:7px;border:1px solid #cfe0e3;border-radius:8px}
button:disabled{opacity:.4;cursor:default}.row{display:flex;flex-wrap:wrap;align-items:center}
details{border-top:1px solid #e1ecee}summary{display:flex;justify-content:space-between;padding:12px 0;cursor:pointer}
summary b{font-variant-numeric:tabular-nums}.body{padding-bottom:12px}p{margin:6px 0;color:#4d6b72}
</style></head><body>
<h1>Water tank control</h1>
<section><h2>Tank</h2><p id="status">Connecting...</p>
<div class="row"><button class="main" id="fill" onclick="go('/manual/fill')">Fill tank</button>
<button class="main" id="drain" onclick="go('/manual/drain')">Drain tank</button></div>
<div class="row"><button class="stop" onclick="go('/manual/stop')">Stop</button></div>
<p>Fill stops at the fill level or after 30 s. Drain stops after the drain time.</p></section>
<section><h2>Automated test</h2><div class="row"><button class="main" id="test" onclick="go('/test/start')">Start test</button>
<button class="stop" id="canceltest" onclick="go('/test/cancel')">Cancel test</button></div>
<p>Takes about 11 minutes. Results are printed on the Serial Monitor.</p></section>
<section><h2>Fill and drain settings</h2>
<p>Water sensor reading now: <b id="raw">--</b></p>
<p><label>Stop filling at <input id="level" type="number" min="1" max="4095"></label>
<button onclick="$('level').value=$('raw').textContent">Use current reading</button></p>
<p><label>Drain for <input id="secs" type="number" min="1" max="600"> seconds</label></p>
<button onclick="go('/settings?fill='+$('level').value+'&drain='+$('secs').value)">Save settings</button></section>
<section><h2>Sensors</h2><p>Tap a sensor to calibrate it.</p><div id="sensors"></div></section>
<section><details style="border:0"><summary>Individual relays</summary><div id="relays"></div></details></section>
<script>
const $=id=>document.getElementById(id);
// key, name, unit, calibration path, state key, done key, step 1, step 2
const CAL=[['do','Dissolved oxygen','mg/L','do','do','do',['setzero','Save zero oxygen'],['set100','Save open air']],
['ph','pH','','ph','ph','ph',['set686','Save pH 6.86'],['set401','Save pH 4.01']],
['tds','TDS','ppm','tds','tds','tds',['set15ppt','Save 15 ppt'],['set25ppt','Save 25 ppt']],
['turbidity','Turbidity','NTU','turbidity','turb','turbidity',['setzero','Save 0 NTU'],['set1000','Save 1000 NTU']]];
const btn=(url,text)=>'<button onclick="go(\''+url+'\')">'+text+'</button>';
const row=(key,name,body)=>'<details><summary>'+name+'<b id="v_'+key+'">--</b></summary><div class="body">'+body+'</div></details>';
$('sensors').innerHTML=CAL.map(c=>row(c[0],c[1],'<p id="s_'+c[0]+'"></p><div id="b_'+c[0]+'"></div>')).join('')
+row('temp','Temperature','<p>No calibration needed.</p>')
+row('water_level','Water level distance',btn('/cal/water/empty','Save as empty')+btn('/cal/water/full','Save as full'));
$('relays').innerHTML=['Sensor power 1','Sensor power 2','Sensor power 3','Water pump','Drain valve']
.map((n,i)=>'<div class="row"><span style="flex:1">'+n+'</span>'+btn('/relay/control?relay='+(i+1)+'&state=1','On')+btn('/relay/control?relay='+(i+1)+'&state=0','Off')+'</div>').join('');
let note='',shown={};
async function go(url){
  try{const r=await(await fetch(url)).json();note=r.message||r.error||'';}catch(e){note='No reply from the ESP32.';}
  refresh();
}
async function refresh(){
  let d;
  try{d=await(await fetch('/sensor/values')).json();}catch(e){$('status').textContent='No reply from the ESP32.';return;}
  const mode=['Idle','Filling','Draining'][d.manual];
  $('status').textContent=(d.testing?'Test running':mode)+'. Water '+(d.water?'detected':'not detected')+'.'+(note?' Last: '+note:'');
  $('fill').disabled=$('drain').disabled=$('test').disabled=d.testing;$('canceltest').disabled=!d.testing;
  const units={temp:'°C',water_level:'cm'};CAL.forEach(c=>units[c[0]]=c[2]);
  for(const k in units)$('v_'+k).textContent=d[k]==='--'?'Not connected':d[k]+' '+units[k];
  $('raw').textContent=d.water_raw;
  if(!shown.settings){shown.settings=true;$('level').value=d.fill_level;$('secs').value=d.drain_time;}
  CAL.forEach(([key,,,path,sk,dk,one,two])=>{
    const step=d[sk+'_cal_state'],done=d[dk+'_calibrated'],base='/cal/'+path+'/';
    $('s_'+key).textContent=step?'Step '+step+' of 2':done?'Calibrated':'Not calibrated';
    if(shown[key]===step)return;
    shown[key]=step;
    const next=step===1?one:two;
    $('b_'+key).innerHTML=step?btn(base+next[0],next[1])+btn(base+'cancel','Cancel'):btn(base+'start','Start calibration')+btn(base+'reset','Reset');
  });
}
refresh();setInterval(refresh,1000);
</script></body></html>)html";

// Sends the control panel page
void sendHTML() {
  espServer.send_P(200, "text/html", PANEL_HTML);
}

// HTTP endpoints used by the calibration page
void setupCalibrationRoutes() {
  espServer.on("/", sendHTML);

  espServer.on("/manual/fill", []() { espServer.send(200, "application/json", String("{\"message\":\"") + startManual(MANUAL_FILL) + "\"}"); });
  espServer.on("/manual/drain", []() { espServer.send(200, "application/json", String("{\"message\":\"") + startManual(MANUAL_DRAIN) + "\"}"); });
  espServer.on("/settings", []() {
    int level = espServer.arg("fill").toInt();
    int seconds = espServer.arg("drain").toInt();
    if (level < 1 || level > 4095 || seconds < 1 || seconds > 600) {
      espServer.send(400, "application/json", "{\"error\":\"Fill level must be 1-4095 and drain time 1-600 s\"}");
      return;
    }
    fill_level = level;
    solenoid_time = seconds;
    preferences.putInt("fill_level", fill_level);
    preferences.putInt("solenoid_time", solenoid_time);
    espServer.send(200, "application/json", "{\"message\":\"Settings saved\"}");
  });
  espServer.on("/manual/stop", []() { stopManual(); espServer.send(200, "application/json", "{\"message\":\"Stopped\"}"); });

  espServer.on("/test/start", []() { startTest(); espServer.send(200, "application/json", "{\"message\":\"Test started\"}"); });
  espServer.on("/test/cancel", []() { cancelTest(); espServer.send(200, "application/json", "{\"message\":\"Test cancelled\"}"); });

  espServer.on("/relay/control", []() {
    if (espServer.hasArg("relay") && espServer.hasArg("state")) {
      int relay = espServer.arg("relay").toInt();
      int state = espServer.arg("state").toInt();
      setRelay(relay, state == 1);
      espServer.send(200, "application/json", "{\"message\":\"Relay " + String(relay) + " turned " + String(state == 1 ? "ON" : "OFF") + "\"}");
    } else {
      espServer.send(400, "application/json", "{\"error\":\"Missing parameters\"}");
    }
  });

  espServer.on("/sensor/values", []() {
    String json = "{";
    json += "\"do\":" + String(sensors.do_ok ? String(sensors.do_value, 2) : "\"--\"") + ",";
    json += "\"do_cal_state\":" + String((int)do_cal_state) + ",";
    json += "\"do_calibrated\":" + String(do_calibrated ? "true" : "false") + ",";
    json += "\"ph\":" + String(sensors.ph_ok ? String(sensors.ph_value, 2) : "\"--\"") + ",";
    json += "\"ph_cal_state\":" + String((int)ph_cal_state) + ",";
    json += "\"ph_calibrated\":" + String(ph_calibrated ? "true" : "false") + ",";
    json += "\"tds\":" + String(sensors.tds_ok ? String(sensors.tds_value, 0) : "\"--\"") + ",";
    json += "\"tds_cal_state\":" + String((int)tds_cal_state) + ",";
    json += "\"tds_calibrated\":" + String(tds_calibrated ? "true" : "false") + ",";
    json += "\"turbidity\":" + String(sensors.turbidity_ok ? String(sensors.turbidity, 0) : "\"--\"") + ",";
    json += "\"turb_cal_state\":" + String((int)turb_cal_state) + ",";
    json += "\"turbidity_calibrated\":" + String(turbidity_calibrated ? "true" : "false") + ",";
    json += "\"temp\":" + String(sensors.temp_ok ? String(sensors.temperature, 1) : "\"--\"") + ",";
    json += "\"water_level\":" + String(sensors.waterlevel_ok ? String(sensors.water_level_cm, 1) : "\"--\"") + ",";
    json += "\"manual\":" + String((int)manual_mode) + ",";
    json += "\"testing\":" + String(state != IDLE ? "true" : "false") + ",";
    json += "\"water\":" + String(sensors.water_detected ? "true" : "false") + ",";
    json += "\"water_raw\":" + String(water_raw) + ",";
    json += "\"fill_level\":" + String(fill_level) + ",";
    json += "\"drain_time\":" + String(solenoid_time);
    json += "}";
    espServer.send(200, "application/json", json);
  });

  espServer.on("/cal/do/start", []() { startDOCalibration(); espServer.send(200, "application/json", "{\"message\":\"Started\"}"); });
  espServer.on("/cal/do/setzero", []() { setDOZeroPoint(); espServer.send(200, "application/json", "{\"message\":\"Zero saved\"}"); });
  espServer.on("/cal/do/set100", []() { setDO100Point(); espServer.send(200, "application/json", "{\"message\":\"100% saved\"}"); });
  espServer.on("/cal/do/cancel", []() { do_cal_state = DO_IDLE; do_cal_printing = false; espServer.send(200, "application/json", "{\"message\":\"Cancelled\"}"); });
  espServer.on("/cal/do/reset", []() { resetDOCalibration(); espServer.send(200, "application/json", "{\"message\":\"Reset\"}"); });

  espServer.on("/cal/ph/start", []() { startPHCalibration(); espServer.send(200, "application/json", "{\"message\":\"Started\"}"); });
  espServer.on("/cal/ph/set686", []() { setPH_6_86_Point(); espServer.send(200, "application/json", "{\"message\":\"pH 6.86 saved\"}"); });
  espServer.on("/cal/ph/set401", []() { setPH_4_01_Point(); espServer.send(200, "application/json", "{\"message\":\"pH 4.01 saved\"}"); });
  espServer.on("/cal/ph/cancel", []() { ph_cal_state = PH_IDLE; ph_cal_printing = false; espServer.send(200, "application/json", "{\"message\":\"Cancelled\"}"); });
  espServer.on("/cal/ph/reset", []() { resetPHCalibration(); espServer.send(200, "application/json", "{\"message\":\"Reset\"}"); });

  espServer.on("/cal/tds/start", []() { startTDSCalibration(); espServer.send(200, "application/json", "{\"message\":\"Started\"}"); });
  espServer.on("/cal/tds/set15ppt", []() { setTDS_15PPT_Point(); espServer.send(200, "application/json", "{\"message\":\"15ppt saved\"}"); });
  espServer.on("/cal/tds/set25ppt", []() { setTDS_25PPT_Point(); espServer.send(200, "application/json", "{\"message\":\"25ppt saved\"}"); });
  espServer.on("/cal/tds/cancel", []() { tds_cal_state = TDS_IDLE; tds_cal_printing = false; espServer.send(200, "application/json", "{\"message\":\"Cancelled\"}"); });
  espServer.on("/cal/tds/reset", []() { resetTDSCalibration(); espServer.send(200, "application/json", "{\"message\":\"Reset\"}"); });

  espServer.on("/cal/turbidity/start", []() { startTurbidityCalibration(); espServer.send(200, "application/json", "{\"message\":\"Started\"}"); });
  espServer.on("/cal/turbidity/setzero", []() { setTurbidityZeroPoint(); espServer.send(200, "application/json", "{\"message\":\"0 NTU saved\"}"); });
  espServer.on("/cal/turbidity/set1000", []() { setTurbidity1000Point(); espServer.send(200, "application/json", "{\"message\":\"1000 NTU saved\"}"); });
  espServer.on("/cal/turbidity/cancel", []() { turb_cal_state = TURB_IDLE; turb_cal_printing = false; espServer.send(200, "application/json", "{\"message\":\"Cancelled\"}"); });
  espServer.on("/cal/turbidity/reset", []() { resetTurbidityCalibration(); espServer.send(200, "application/json", "{\"message\":\"Reset\"}"); });

  espServer.on("/cal/water/empty", []() { empty_dist = sensors.water_level_cm; empty_cal = true; preferences.putFloat("empty_dist", empty_dist); espServer.send(200, "application/json", "{\"message\":\"Empty level set\"}"); });
  espServer.on("/cal/water/full", []() { full_dist = sensors.water_level_cm; full_cal = true; preferences.putFloat("full_dist", full_dist); espServer.send(200, "application/json", "{\"message\":\"Full level set\"}"); });
}

// Runs once: pins, saved calibration, sensors, WiFi, web server
void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n╔════════════════════════════════════════╗");
  Serial.println("║     ESP32 Water Quality System       ║");
  Serial.println("╚════════════════════════════════════════╝\n");

  pinMode(RELAY_SENSOR1, OUTPUT);
  pinMode(RELAY_SENSOR2, OUTPUT);
  pinMode(RELAY_SENSOR3, OUTPUT);
  pinMode(RELAY_WATER_PUMP, OUTPUT);
  pinMode(RELAY_SOLENOID, OUTPUT);
  digitalWrite(RELAY_SENSOR1, HIGH);
  digitalWrite(RELAY_SENSOR2, HIGH);
  digitalWrite(RELAY_SENSOR3, HIGH);
  digitalWrite(RELAY_WATER_PUMP, HIGH);
  digitalWrite(RELAY_SOLENOID, HIGH);

  pinMode(WATER_DETECT_PIN, INPUT);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  analogSetAttenuation(ADC_11db);
  analogReadResolution(12);

  preferences.begin("calib", false);

  do_zero_raw = preferences.getFloat("do_zero_raw", 0.0);
  do_100_raw = preferences.getFloat("do_100_raw", 0.0);
  do_calibrated = preferences.getBool("do_calibrated", false);

  ph_zero_raw = preferences.getFloat("ph_zero_raw", 0.0);
  ph_slope_raw = preferences.getFloat("ph_slope_raw", 0.0);
  ph_calibrated = preferences.getBool("ph_calibrated", false);

  tds_15ppt_raw = preferences.getFloat("tds_15ppt_raw", 0.0);
  tds_25ppt_raw = preferences.getFloat("tds_25ppt_raw", 0.0);
  tds_calibrated = preferences.getBool("tds_calibrated", false);

  turbidity_zero_raw = preferences.getFloat("turbidity_zero_raw", 0.0);
  turbidity_1000_raw = preferences.getFloat("turbidity_1000_raw", 0.0);
  turbidity_calibrated = preferences.getBool("turbidity_calibrated", false);

  empty_dist = preferences.getFloat("empty_dist", 0.0);
  full_dist = preferences.getFloat("full_dist", 0.0);
  solenoid_time = preferences.getInt("solenoid_time", 10);
  fill_level = preferences.getInt("fill_level", 1000);

  if (empty_dist > 0 && full_dist > 0) { empty_cal = true; full_cal = true; }

  ds18b20.begin();

  Serial.print("[WIFI] Connecting");
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.println("\n[WIFI] Connected");
  Serial.print("[WIFI] IP: ");
  Serial.println(WiFi.localIP());

  setupCalibrationRoutes();
  espServer.begin();
  Serial.print("[WEB] http://");
  Serial.println(WiFi.localIP());

  mqttClient.setServer(MQTT_SERVER, MQTT_PORT);
  mqttClient.setSocketTimeout(2);  // seconds; loop() makes the connection

  checkConnections();
  Serial.println("\n✅ System Ready!");
  Serial.println("Waiting for commands...\n");
}

// True while an automatic fill or drain is running and must be stopped on time
bool waterMoving() {
  return manual_mode != MANUAL_OFF || state == PUMP_ON || state == WAIT_WATER
      || state == SOLENOID_ON || state == DONE;
}

// Keeps RabbitMQ connected. Used instead of connectRabbitMQ(), which retries
// forever and would stop loop() from turning off the pump and drain valve.
// One attempt can still block for a few seconds, so none is made while water moves.
void updateRabbitMQ() {
  if (mqttClient.connected()) { mqttClient.loop(); return; }
  if (waterMoving() || WiFi.status() != WL_CONNECTED) return;
  if (millis() - last_reconnect < RECONNECT_INTERVAL) return;

  Serial.println("Connecting to RabbitMQ...");
  if (mqttClient.connect("NODEMCU_CRAB_WATER_SENSORS", MQTT_USERNAME, MQTT_PASSWORD)) {
    Serial.println("RabbitMQ Connected!");
  } else {
    Serial.printf("RabbitMQ connection failed. State: %d\n", mqttClient.state());
  }
  last_reconnect = millis();
}

// Each task runs on its own interval, so none of them needs a long delay
void loop() {
  espServer.handleClient();

  static unsigned long last_state = 0, last_sensor = 0, last_check = 0;
  unsigned long now = millis();

  updateRabbitMQ();

  if (now - last_state >= 50) { updateTestMachine(); last_state = now; }
  if (now - last_sensor >= 100) { updateSensors(); last_sensor = now; }
  if (now - last_check >= 5000) { checkConnections(); last_check = now; }

  updateManual();

  // Publish the readings every 2 seconds. -1 means not available.
  unsigned long currentMillis = millis();
  if (currentMillis - previousMillis >= PUBLISH_INTERVAL) {
    previousMillis = currentMillis;

    float temperature = sensors.temp_ok ? sensors.temperature : -1.0f;
    float ph = sensors.ph_ok ? sensors.ph_value : -1.0f;
    float salinity = sensors.tds_ok ? sensors.tds_value / 1000.0f : -1.0f;  // TDS ppm to ppt
    float ammonia = -1.0f;  // no ammonia sensor yet
    float turbidity = sensors.turbidity_ok ? sensors.turbidity : -1.0f;
    float dissolvedOxygen = sensors.do_ok ? sensors.do_value : -1.0f;

    rabbitMQSending(temperature,ph,salinity,ammonia,turbidity,dissolvedOxygen); 

  }

  delay(1);
}
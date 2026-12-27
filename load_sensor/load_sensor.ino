// Load sensor only (ESP32 + HX711), with WiFi for RabbitMQ (MQTT).
// Shows the weight on the Serial Monitor (115200 baud), which can also
// tare and calibrate.
// Uses the same pins and saved factor as the main water quality sketch.
//
// Serial commands (type, then Enter):
//   t          tare (set the current load as zero)
//   c <grams>  calibrate with a known weight, e.g. "c 500"
//   f <factor> set the scale factor directly, e.g. "f -7050"
//   a <delta>  nudge the factor up or down, e.g. "a -10"
#include <WiFi.h>
#include <HX711.h>
#include <Preferences.h>
#include <PubSubClient.h>

// ---- WiFi settings: same as the main sketch ----
const char* ssid = "HUAWEI-z3UH";
const char* password = "NargatanFMLY";

// ================= RABBITMQ CONFIGURATION =================
const char* MQTT_SERVER = "192.168.0.148";   // Server IP address: edit only this
const int MQTT_PORT = 1883;

const char* MQTT_USERNAME = "rabbitmq";
const char* MQTT_PASSWORD = "rabbitmq";
const char* MQTT_TOPIC = "crab/scale";

#define LOADCELL_DOUT 25
#define LOADCELL_SCK 26

const unsigned long READY_TIMEOUT_MS = 1000;
const unsigned long READ_INTERVAL_MS = 1000;

HX711 scale;
Preferences preferences;
PubSubClient mqttClient(espClient);

float cal_factor = -7050.0;
float weight = 0.0;
bool loadcell_ok = false;
bool tared = false;
bool wifi_connected = false;
unsigned long last_read = 0;

// NOTE!: DONT EDIT THIS
// ================= 2. RABBITMQ CONNECTION =================
void connectRabbitMQ() {
  while (!mqttClient.connected()) {
    Serial.println("Connecting to RabbitMQ...");

    if (mqttClient.connect(
      "NODEMCU_CRAB_SCALE_SENSOR",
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
void rabbitMQSending(float scales) {
  char payload[100];

  snprintf(
    payload,
    sizeof(payload),
    "{\"weight\":%.2f,\"unit\":\"grams\"}",
    scales
  );

  Serial.printf(
    "==============================\n"
    "Crab Weight: %.2f grams\n"
    "Publishing: %s\n",
    scales,
    payload
  );

  if (mqttClient.publish(MQTT_TOPIC, payload)) {
    Serial.println("RabbitMQ: Message Sent!");
  } else {
    Serial.println("RabbitMQ: Publish Failed!");
  }
}

// ---- Load cell (each action returns a message for the user) ----
bool loadCellReady() {
  loadcell_ok = scale.wait_ready_timeout(READY_TIMEOUT_MS);
  return loadcell_ok;
}

String tareScale() {
  if (!loadCellReady()) return "HX711 not responding. Check VCC, GND, DOUT=25, SCK=26";
  scale.tare(10);
  tared = true;
  return "Tared";
}

// Applies and saves a new scale factor
String updateFactor(float new_factor) {
  if (new_factor == 0.0 || !isfinite(new_factor)) return "Invalid factor, not saved";
  cal_factor = new_factor;
  scale.set_scale(cal_factor);
  preferences.putFloat("weight_factor", cal_factor);
  return "Factor saved: " + String(cal_factor, 2);
}

// Nudges the scale factor up or down
String adjustFactor(float delta) {
  return updateFactor(cal_factor + delta);
}

// Computes the factor from a known weight already on the load cell
String calibrate(float known_grams) {
  if (!(known_grams > 0)) return "Enter the known weight in grams";
  if (!tared) return "Remove the load and tare first";
  if (!loadCellReady()) return "HX711 not responding";
  return updateFactor(scale.get_value(10) / known_grams);
}

void readWeight() {
  if (!tared) {  // retries until the HX711 is connected
    Serial.println("[LOAD] " + tareScale());
    return;
  }
  if (!loadCellReady()) {
    Serial.println("[LOAD] HX711 not responding");
    return;
  }
  weight = scale.get_units(3);
  Serial.printf("Weight: %.1f g\n", weight);
  rabbitMQSending(weight);
}

void handleCommand() {
  if (!Serial.available()) return;
  String line = Serial.readStringUntil('\n');
  line.trim();
  if (line.length() == 0) return;

  float value = line.substring(1).toFloat();
  String message;
  switch (line[0]) {
    case 't': message = tareScale(); break;
    case 'c': message = calibrate(value); break;
    case 'f': message = updateFactor(value); break;
    case 'a': message = adjustFactor(value); break;
    default: message = "Commands: t | c <grams> | f <factor> | a <delta>";
  }
  Serial.println("[LOAD] " + message);
}

// Prints the address whenever WiFi connects; never blocks the readings
void checkWiFi() {
  bool connected = WiFi.status() == WL_CONNECTED;
  if (connected == wifi_connected) return;
  wifi_connected = connected;
  if (connected) Serial.println("[WIFI] Connected. IP: " + WiFi.localIP().toString());
  else Serial.println("[WIFI] Disconnected");
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\nLoad sensor. Commands: t | c <grams> | f <factor> | a <delta>");

  // Same storage as the main sketch, so the calibration carries over
  preferences.begin("calib", false);
  cal_factor = preferences.getFloat("weight_factor", -7050.0);
  Serial.printf("[LOAD] Factor: %.2f\n", cal_factor);

  scale.begin(LOADCELL_DOUT, LOADCELL_SCK);
  scale.set_scale(cal_factor);
  Serial.println("[LOAD] " + tareScale());  // keep the load cell empty at startup

  Serial.println("[WIFI] Connecting...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  connectRabbitMQ();
}

void loop() {
  checkWiFi();
  handleCommand();

  // Check RabbitMQ connection
  if (!mqttClient.connected()) {
    connectRabbitMQ();
  }

  mqttClient.loop();

  if (millis() - last_read >= READ_INTERVAL_MS) {
    readWeight();
    last_read = millis();
  }
  delay(1);
}

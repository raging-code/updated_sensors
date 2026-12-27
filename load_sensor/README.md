# Crab Scale (Load Sensor)

Weighs crabs with a load cell and sends the weight to RabbitMQ over MQTT.

## How it works

```
+-----------+      +-------+      +-------+   every 1 sec   +----------+      +----------+
| Load cell | ---> | HX711 | ---> | ESP32 | --------------> | RabbitMQ | ---> | Your app |
+-----------+      +-------+      +-------+   crab/scale    +----------+      +----------+
```

The weight also shows on the Serial Monitor, where you can tare and calibrate.

## What it sends

Topic: `crab/scale`

```
{"weight":250.00,"unit":"grams"}
```

If the HX711 does not respond, no message is sent.

## Wiring

| HX711 | ESP32 |
|---|---|
| VCC | 3.3V |
| GND | GND |
| DOUT (DT) | GPIO 25 |
| SCK | GPIO 26 |

## Known issues

Fix these in `load_sensor.ino` before uploading, then delete this section.

- `WiFiClient espClient;` is missing above `PubSubClient mqttClient(espClient);`, so the sketch does not compile.
- `mqttClient.setServer(MQTT_SERVER, MQTT_PORT);` is missing from `setup()`, so RabbitMQ cannot connect.
- `connectRabbitMQ()` retries forever. While RabbitMQ is unreachable, there are no readings and commands do not work.

## Setup

1. **Libraries:** install an HX711 library that provides `HX711.h` (such as the one by Bogdan Necula) and `PubSubClient` by Nick O'Leary.
2. **Edit the sketch:** set `ssid`, `password`, `MQTT_SERVER`, `MQTT_USERNAME` and `MQTT_PASSWORD`. Use 2.4 GHz WiFi.
3. **Upload:** keep the scale empty when the ESP32 starts, because it tares by itself.
4. **Check:** open the Serial Monitor at 115200 baud.

RabbitMQ needs its MQTT plugin enabled and port 1883 open.

## Serial commands

Type the command in lowercase, then press Enter.

| Command | What it does | Example |
|---|---|---|
| `t` | Tare: set the current load as zero | `t` |
| `c <grams>` | Calibrate with a known weight | `c 500` |
| `f <factor>` | Set the scale factor directly | `f -7050` |
| `a <delta>` | Nudge the scale factor up or down | `a -10` |

## Calibrate

1. Remove everything from the scale and send `t`.
2. Put a known weight on the scale, such as 500 g.
3. Send `c 500`, using your weight in grams.
4. Check that the displayed weight is correct.

The factor is saved and stays after a restart. The main water quality sketch uses the same saved factor if it runs on the same ESP32.

## Troubleshooting

| Problem | Try this |
|---|---|
| `HX711 not responding` | Check VCC, GND, DOUT = 25 and SCK = 26 |
| Weight is not zero when empty | Empty the scale and send `t` |
| Weight is wrong | Calibrate again |
| `Remove the load and tare first` | Empty the scale, send `t`, then calibrate |
| `Connection Failed` | Check the WiFi, server IP, username, password and port 1883 |
| `Publish Failed!` | Check the RabbitMQ connection |

## Reminders

- Give each device its own MQTT client ID. This one uses `NODEMCU_CRAB_SCALE_SENSOR`.
- Do not edit the functions marked `DONT EDIT THIS`.
- Remove real passwords before committing.

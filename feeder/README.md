# Crab Feeder

Send a text command over MQTT to choose which of the 25 feeders to run.

## Feeder names

There are 5 groups (A to E) with 5 feeders each.

| Group | 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|
| **A** | A1 | A2 | A3 | A4 | A5 |
| **B** | B1 | B2 | B3 | B4 | B5 |
| **C** | C1 | C2 | C3 | C4 | C5 |
| **D** | D1 | D2 | D3 | D4 | D5 |
| **E** | E1 | E2 | E3 | E4 | E5 |

## Commands

| To feed | Send | Feeders that run |
|---|---|---|
| One feeder | `A1` | A1 |
| One group | `A` | A1 to A5 |
| Several groups | `ABE` | A1 to A5, B1 to B5, E1 to E5 |
| All feeders | `ALL` | A1 to E5 (all 25) |

### Skip feeders

Add `!` after the target, then the feeders to skip, separated by commas.

| Send | Feeders that run |
|---|---|
| `A!A3` | A1, A2, A4, A5 |
| `ALL!A3` | All except A3 |
| `ALL!A3,B2` | All except A3 and B2 |
| `ABCE!A3` | Groups A, B, C and E, except A3 |

### Rules

- Upper or lower case both work: `a1` is the same as `A1`.
- Do not put spaces between skipped feeders. With `ALL!A3, B2`, B2 is **not** skipped.
- Skip feeders by full name. `ALL!A` does **not** skip group A; use `BCDE` instead.
- To feed several single feeders, send one command for each. `A1,B2` is invalid.
- Feeders run one at a time, in order from A1 to E5, about 1 second each. `ALL` takes about 25 seconds.

## MQTT topics

| Topic | Direction | Content |
|---|---|---|
| `crab/feeder/command` | To the feeder | Plain text command, such as `A1` |
| `crab/feeder/status` | From the feeder | JSON status |

## Status messages

| When | Message |
|---|---|
| A feeder finishes (one message each) | `{"command":"FEED","feeder":"A1","status":"COMPLETED"}` |
| The command is invalid | `{"command":"F1","feeder":"","status":"INVALID_COMMAND"}` |
| Every 2 seconds while idle | `{"command":"PING","feeder":"","status":"ONLINE"}` |

Skipped feeders send no message. `PING` pauses while feeders are running.

## Current limitation

The sketch does not control a motor or servo yet. For each feeder it only blinks the built-in LED, then reports `COMPLETED`.

## Setup

1. In `feeder.ino`, set `WIFI_SSID`, `WIFI_PASSWORD` and `MQTT_SERVER` (the RabbitMQ server's IP address). The ESP8266 needs 2.4 GHz WiFi.
2. Enable the MQTT plugin on the RabbitMQ server: `rabbitmq-plugins enable rabbitmq_mqtt`. The sketch uses port 1883.
3. In Arduino IDE, install the ESP8266 board package and the **PubSubClient** library.
4. Upload the sketch, then open Serial Monitor at 115200 baud.
5. Send `A1` to `crab/feeder/command` to test.

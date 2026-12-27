# Water Quality Monitor

## How it works

```
+---------+      +-------+   every 2 sec   +----------+      +----------+
| Sensors | ---> | ESP32 | --------------> | RabbitMQ | ---> | Your app |
+---------+      +-------+   crab/sensor   +----------+      +----------+
                     ^
                     |
              +--------------+
              | Control page |   http://<ESP32-IP>
              +--------------+
```

The ESP32 reads the sensors and sends the values to RabbitMQ. Use the control page to fill, drain, test and calibrate.

## What it sends

```
{
  "temperature": 28.50,        °C
  "ph": 7.80,
  "salinity": 20.15,           ppt
  "ammonia": -1.000,           mg/L (no sensor yet, always -1)
  "turbidity": 12.00,          NTU
  "dissolved_oxygen": 6.50     mg/L
}
```

**`-1` means no reading.** Do not count it as a real value.

## RabbitMQ dos and don'ts

| ✅ Do | ❌ Don't |
|---|---|
| Change only `MQTT_SERVER` when the server IP changes | Use `localhost` as the server IP |
| Use the same username and password as the server | Use the `guest` account |
| Give each device its own client ID | Use the same client ID on two devices |
| Send all 6 values, in the order above | Rename the values or edit `DONT EDIT THIS` functions |
| Send `-1` when there is no reading | Send `0` when there is no reading |
| Let `updateRabbitMQ()` connect | Call `connectRabbitMQ()`; the pump or drain could stay on |
| Keep `loop()` fast | Add long `delay()` calls in `loop()` |
| Remove real passwords before committing | Commit real passwords |

## Setup

```
1. Server  --->  2. Edit sketch  --->  3. Upload  --->  4. Check
```

**1. Server:** run these commands, then allow port 1883 in the firewall.

```
rabbitmq-plugins enable rabbitmq_mqtt
rabbitmqctl add_user rabbitmq <password>
rabbitmqctl set_permissions -p "/" rabbitmq ".*" ".*" ".*"
```

**2. Edit sketch:** set `ssid`, `password`, `MQTT_SERVER`, `MQTT_USERNAME` and `MQTT_PASSWORD`. Use 2.4 GHz WiFi.

**3. Upload:** in Arduino IDE, install **PubSubClient** (2.8 or newer), **OneWire** and **DallasTemperature**, then upload.

**4. Check:** open Serial Monitor at 115200 baud. You should see `RabbitMQ: Message Sent!`.

If your app uses a RabbitMQ queue, bind it to `amq.topic` with the routing key `crab.sensor` (with a dot).

## If it does not connect

| Serial Monitor shows | Check |
|---|---|
| State `-2` or `-4` | Server IP, port 1883, firewall |
| State `4` | Username and password |
| State `5` | User permissions |
| Stuck at `[WIFI] Connecting` | WiFi name and password |

## Automated test

```
Sensors ON -> Fill -> Wait 10 min -> Print readings -> Sensors OFF -> Drain
```

Press **Start test** on the control page. It takes about 11 minutes. Results appear in Serial Monitor only.

## Calibration

```
Start calibration -> Save step 1 -> Save step 2 -> Done
```

| Sensor | Step 1 | Step 2 |
|---|---|---|
| Dissolved oxygen | Zero-oxygen solution | Open air |
| pH | 6.86 | 4.01 |
| TDS | 15 ppt | 25 ppt |
| Turbidity | 0 NTU (distilled water) | 1000 NTU |

For water level, press **Save as empty** and **Save as full** when the tank is at each level.

## Wiring

```
SENSORS                      RELAYS (LOW = on)
Dissolved oxygen  -> 32      Sensor power 1  -> 27
pH                -> 35      Sensor power 2  -> 14
TDS               -> 34      Sensor power 3  -> 13
Turbidity         -> 36      Water pump      -> 12
Temperature       -> 5       Drain valve     -> 33
Water detect      -> 39
Ultrasonic TRIG   -> 18
Ultrasonic ECHO   -> 19
```

## ⚠️ Remember

- **Individual relays do not turn off by themselves.** If you turn on the pump or drain there, turn it off yourself.
- **Trust readings only while the sensors are on.** The ESP32 keeps sending values even when sensor power is off.
- **Calibrate turbidity again after every restart.** It is not saved yet because of a bug in the sketch.

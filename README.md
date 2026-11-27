# ESP8266-NTP-RELAY-SCHEDULER — switch a relay on a daily time schedule using NTP time on an ESP8266, no RTC module needed

IoT example by [Fluidwire](https://fluidwire.com/).

The ESP8266 gets the time from the internet (NTP), converts it to Philippine time, and switches a relay ON and OFF in one or more daily windows — no DS3231 or other RTC module required. You can force the relay ON or OFF from any MQTT client; that manual override automatically expires the next time the schedule itself switches, so a forgotten override never leaves the pump or lights in the wrong state for days. This is the cheapest way to build grow-light timers, aquarium lights, water-pump schedules and classroom bell prototypes when WiFi is available.

## What it does

- Syncs time from `ph.pool.ntp.org` / `pool.ntp.org` in the background with `configTime()` and a POSIX TZ string (`PST-8` = Philippines, UTC+8, no DST)
- Supports up to 8 daily ON/OFF windows, set in `config.h` — including windows that wrap past midnight (e.g. 22:00 → 05:30)
- Starts with the relay OFF and keeps it OFF until the clock is valid (fail-safe when WiFi/NTP is down at boot)
- Accepts `ON`, `OFF` and `AUTO` on an MQTT command topic; an `ON`/`OFF` override lasts until the next schedule boundary, `AUTO` cancels it immediately
- Publishes a retained JSON status (relay state, mode, local time, time-valid flag) every minute and on every change
- Non-blocking WiFi and MQTT reconnects — once the time is synced, the schedule keeps running from the ESP8266's internal clock even if WiFi drops
- Works with both active-LOW (common blue modules) and active-HIGH relay boards via one `#define`

## Required hardware

- 1x ESP8266 board (NodeMCU 1.0 / Wemos D1 mini)
- 1x relay module (single channel, 3.3/5V logic)
- Jumper wires, breadboard
- A 2.4 GHz WiFi network with internet access (for NTP)

## Required libraries

Install via **Arduino Library Manager**:

- `PubSubClient` by Nick O'Leary

`ESP8266WiFi` and `time.h` ship with the **ESP8266 Arduino core** — install the core via **Boards Manager**: add `https://arduino.esp8266.com/stable/package_esp8266com_index.json` to **Additional Boards Manager URLs**, then search for `esp8266` by ESP8266 Community.

## Wiring

| Module pin | ESP8266 pin  |
|------------|--------------|
| Relay VCC  | 5V (VIN)     |
| Relay GND  | GND          |
| Relay IN   | GPIO5 / D1   |

Power the relay coil from 5V (the `VIN`/`5V` pin when the board is on USB). GPIO5 (D1) is used because it has no boot-strapping role, so the relay doesn't click during reset. Keep mains wiring on the relay's screw-terminal side away from the low-voltage side, and if you're switching mains, do it in a proper enclosure.

## Setup

1. Copy `config.h.example` to `config.h` in the same folder.
2. Edit `config.h`: WiFi SSID/password, MQTT broker, command/state topics, and your `SCHEDULE_WINDOWS` (24-hour clock, `{ onHour, onMin, offHour, offMin }`).
3. Outside the Philippines? Change `TZ_INFO` to your POSIX TZ string (e.g. `"SGT-8"`, `"JST-9"`, `"EST5EDT,M3.2.0,M11.1.0"`).
4. Most blue relay modules are **active-LOW** — leave `RELAY_ACTIVE_HIGH` at `0`. If the relay is on when it should be off, change it to `1`.
5. In the Arduino IDE, select **Tools → Board → NodeMCU 1.0 (ESP-12E Module)** (or **LOLIN(WEMOS) D1 R2 & mini**) and the correct COM port.
6. Click **Upload**.

To override from your PC (with the Mosquitto clients installed):

```
mosquitto_pub -h broker.hivemq.com -t fluidwire/demo/relay-sched/cmd -m ON
mosquitto_pub -h broker.hivemq.com -t fluidwire/demo/relay-sched/cmd -m AUTO
mosquitto_sub -h broker.hivemq.com -t fluidwire/demo/relay-sched/state -v
```

## Expected output

On the serial monitor (**Tools → Serial Monitor**, baud **115200**):

```
Fluidwire ESP8266 NTP relay scheduler
Window 1: ON 06:00  OFF 08:00
Window 2: ON 18:00  OFF 22:30
WiFi: connecting to my-wifi ...
MQTT: connecting to broker.hivemq.com:1883 ... OK
NTP: time synced
Fri 2026-11-27 17:58  relay=OFF  mode=auto
MQTT pub fluidwire/demo/relay-sched/state -> {"relay":"OFF","mode":"auto","time":"17:58","time_valid":true}
MQTT cmd fluidwire/demo/relay-sched/cmd <- ON
  mode -> override_on
17:58 relay -> ON (override_on)
Fri 2026-11-27 17:58  relay=ON  mode=override_on
...
Schedule boundary reached -> override expired, back to auto
Fri 2026-11-27 18:00  relay=ON  mode=auto
```

## Troubleshooting

- **Stuck on `WiFi: connecting ...`** — the ESP8266 only supports 2.4 GHz networks. Check the SSID/password in `config.h` and that the router isn't 5 GHz-only.
- **`NTP: time synced` never appears** — the network has WiFi but no internet, or UDP port 123 is blocked (common on school/campus networks). The relay stays OFF by design. Try a phone hotspot, or set `NTP_SERVER_1` to your router/campus NTP server.
- **Time is exactly 8 hours off** — `TZ_INFO` is wrong. POSIX TZ signs are inverted: Philippines is `"PST-8"`, not `"PST+8"`.
- **Relay is ON when it should be OFF (and vice-versa)** — your module's logic is inverted relative to the default. Flip `RELAY_ACTIVE_HIGH` between `0` and `1`.
- **Override "disappears" a few minutes later** — that's the design: an override expires the next time the schedule changes state. Send `ON`/`OFF` again after the boundary, or edit the schedule.
- **`MQTT: ... FAIL rc=-2`** — the broker is unreachable. Public brokers occasionally go down; try `test.mosquitto.org` or your own broker. The schedule keeps running without MQTT.
- **Relay clicks at power-up** — you've moved it to a boot-strapping pin (GPIO0, GPIO2, GPIO15). Keep it on GPIO5/D1 or GPIO4/D2.

## Security note

`config.h` holds your WiFi password and broker credentials — it's listed in `.gitignore`, so never commit it. Public brokers like `broker.hivemq.com` are readable *and writable* by anyone who knows the topic name: anybody could switch your relay. For anything beyond a bench demo, use a private broker with a username/password (and ideally TLS) and pick non-guessable topic names.

## License

MIT — see [LICENSE](LICENSE).

## Got stuck?

Drop by [fluidwire.com](https://fluidwire.com/) — we ship IoT building blocks and are happy to help.

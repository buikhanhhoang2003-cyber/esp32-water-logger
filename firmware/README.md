# Logger firmware: source layout

ESP-IDF project `water_logger`, in layers; a layer uses only the layers below it:

| Layer | Folder | Holds |
|---|---|---|
| application | `application/` | The logger: settings, topics, commands, read cycle; one module per job |
| middleware | `middleware/` | Services with no knowledge of the board wiring or of the logger: Wi-Fi, MQTT, OTA, NVS, JSON |
| hardware | `hardware/` | Drivers of the ESP32 peripherals and of the devices on the wires: RS485 meters, LEDs, USB UART |

Below them all: ESP-IDF (FreeRTOS, drivers, lwIP, esp-mqtt, NVS).

## Main loop

```mermaid
flowchart TD
    Boot["app_main: device, settings, LEDs, commands (USB), records queue, meters (RS485), network"] --> Cycle
    Cycle["run_cycle"] --> Read["meters_read: every listed meter; new meter at address 1"]
    Read --> Store["records_store: record into the flash queue"]
    Store --> Beat["records_heartbeat (every 60 s)"]
    Beat --> Send["records_send: queued records until acknowledged or 4/5 of the interval"]
    Send --> Idle["idle_until next cycle"]
    Idle --> Work["commands_run (USB/MQTT), meters_scan_step,<br/>network_publish_config, firmware_update_poll"]
    Work --> Idle
    Idle --> Cycle
```

Everything above runs in the main task. Other tasks only queue work for it: the USB link and the
MQTT client post commands (`commands_post`), the OTA download runs in its own task and
`firmware_update_poll` picks up how it ended. So the modules need no locks.

## `application/` modules

| Module | Job | Uses |
|---|---|---|
| `main.c` | Start-up order, read cycle, idle loop | all below |
| `device` | Device ID, firmware version, uptime, reset reason, SNTP clock, restart | `nvs_flash` |
| `settings` | Running configuration: load, apply (save + tell `meters` and `network`), restart needed? | `device_config` |
| `meters` | Owns the RS485 bus and the readings: read (or simulate), new-meter assignment, scan of the listed addresses | `ddsu666`, `meter_bus`, `modbus` |
| `records` | Records into the queue, sending them, heartbeats | `record_queue`, `telemetry`, `network` |
| `network` | Wi-Fi + MQTT start, per-device topics, command replies, retained config, network LED state | `wifi_link`, `mqtt_link` |
| `firmware_update` | OTA: who asked, report the end, restart, confirm or roll back | `ota_update` |
| `commands` | Command queue, dispatch table, reply routing (USB or MQTT) | `usb_link`, `network` |
| `cmd_system.c` | `info`, `wifi_scan`, `ota`, `restart`, `factory_reset` | |
| `cmd_config.c` | `config_get`, `config_set` | `settings` |
| `cmd_meters.c` | `meter_list/add/delete/set_all`, `readings`, `bus_scan` | `settings`, `meters` |

A new command: write the handler in the matching `cmd_*.c`, declare it in `command_handlers.h`,
add a line to `command_table` in `commands.c`, document it in `docs/giao-thuc-lenh.md`.

## Layers

### `middleware/`

| Component | Job | Depends on |
|---|---|---|
| `meter_bus` | Bus upkeep: new meter at address 1, scan of the listed addresses | `meter`, `ddsu666`, `modbus` |
| `device_config` | Settings in NVS with menuconfig defaults | `meter` |
| `record_queue` | Persistent FIFO of records in the `queue` partition | – |
| `telemetry` | JSON of records, heartbeats and reply pieces (pure, also built on a PC by `test/test_host.c`) | `meter`, `json` |
| `wifi_link` | Wi-Fi station: connect, reconnect, scan, RSSI, IP, power save | – |
| `mqtt_link` | MQTT client: status/last will, command subscription, publish (acknowledged or not) | – |
| `ota_update` | Download an image over HTTP(S) (resuming), check SHA-256, rollback helpers | – |

### `hardware/`

| Component | Job | Depends on |
|---|---|---|
| `modbus` | Modbus RTU master on the RS485 UART | – |
| `ddsu666` | CHINT DDSU666 registers: read, identify, change address | `meter`, `modbus` |
| `meter` | Meter list (type + address) and reading types/statuses, shared by the meter drivers | – |
| `status_led` | The three status LEDs | – |
| `usb_link` | `@{json}` command lines on the console UART | – |

A new meter model: a driver next to `ddsu666` in `hardware/` that fills `meter_reading_t`.

## Tests

- `test/test_host.c`: meter list and JSON on a PC (command in its header comment).
- `dev.bat test`: Smart Home Monitor, DDSU666 app, broker.
- On a board: `docs/quy-trinh-test.md`.

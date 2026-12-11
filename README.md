# Firmware

Every poll interval the logger reads the meters on its RS485 bus, queues a record in flash and
sends queued records to the MQTT broker until each is acknowledged; between cycles it runs
commands from Smart Home Monitor (USB) or the server (MQTT). Source layout, main loop and the job
of each module and component: [firmware/README.md](firmware/README.md).

# Repository layout

| Path | Contents |
| --- | --- |
| `firmware/` | ESP-IDF project of the logger (`water_logger`) |
| `firmware/hardware/` | Drivers: Modbus RTU on RS485, DDSU666 meter, meter types, status LEDs, USB command line ([list](firmware/README.md#layers)) |
| `firmware/middleware/` | Services: Wi-Fi, MQTT, OTA, settings and record queue in NVS, telemetry JSON, RS485 bus upkeep |
| `tools/smart-home-monitor/` | PC app (Python/Qt): configure a logger over USB (Wi-Fi, broker, meter list), manage and update loggers over MQTT ([README](tools/smart-home-monitor/README.md)); commands and topics in [docs/giao-thuc-lenh.md](docs/giao-thuc-lenh.md) |
| `tools/ddsu666/` | PC app and ESP32 RS485 bridge firmware to read and configure CHINT DDSU666 meters ([README](tools/ddsu666/README.md)) |
| `server/` | Linux server setup run by `dev.bat`: Mosquitto broker with per-device ACL (`broker-deploy`), firmware files served by Caddy for OTA (`fw-upload`) |
| `tools/local-broker/` | Local MQTT broker (Node.js) that receives the logger's messages during tests |
| `docs/` | Guides in Vietnamese: build and flash, command protocol and topics, test procedure; `docs/references/`: vendor sample code for the iMaker ESP32 board |
| `dev.bat`, `dev.ps1` | One script for building, flashing and running all of the above |

# Build, flash and run

`dev.bat` drives everything; `dev.bat help` lists every command and option.

```
dev.bat config                 # logger settings: Wi-Fi, MQTT broker, building and room IDs
dev.bat flash -Port COM16      # build and flash the logger, then show its log
dev.bat broker                 # local MQTT broker that receives the logger's messages
dev.bat bridge -Port COM16     # flash the DDSU666 RS485 bridge and open the meter tool
dev.bat test                   # tests of the DDSU666 tool and the broker
```

The script activates ESP-IDF 5.3+ from `C:\Espressif` by itself (`-IdfPath` to point elsewhere) and needs
Python 3 with Tkinter for the meter tool and Node.js 20+ for the broker. RS485 defaults (UART2, TX GPIO16,
RX GPIO17, no DE pin, 9600 bps 8N1) match the iMaker board and a DDSU666 meter. `firmware/sdkconfig`
holds Wi-Fi and MQTT credentials and is not committed.

Step-by-step guide in Vietnamese (configuration, MQTT test, DDSU666 tool, troubleshooting):
[docs/huong-dan-build-nap-chay.md](docs/huong-dan-build-nap-chay.md).

# Team 26 Project: Poll Response Collection System

This project is an autonomous polling station that can collect responses from individuals passing through an area. It is designed to sense when an individual passes by and display a question to be answered. The respondant can use either of the two buttons to relay a yes or a no answer to the system. That system then sends a json packet of information to an emqx cloud over mqtt using port 8883. A laptop can use Node-RED to subscribe to the topic in order to recieve this sent information, draw a live dashboard, and write that information to a csv file to be stored locally and accessed by the team.

```
PIR motion sensor -> Respondant input -> ESP32 --Wi-Fi/TLS/MQTT:8883--> HiveMQ Cloud --> Node-RED (dashboard + csv file)
```

## In order to run this program
1. Open this folder in VS Code with PlatformIO. Build once to download the libraries.
2. Ensure that the pins the parts are plugged into match the pins specified in iot_pins.h
3. Upload, open the Serial Monitor (115200). On first boot, type your Wi-Fi and HiveMQ
   credentials when asked. They are stored in NVS flash, not in the code.
4. Node-RED: import `nodered/flows.json`, set the broker host and credentials, deploy, open
   http://localhost:1880/dashboard

Serial commands: at startup `PROVISION` / `FORGET` (3 s window, press EN to reboot);
while running `HELP`, `STATUS`, `PUB`, `PROVISION`, `FORGET`.

Wiring: nothing new. BMP280 on I2C (SDA 21, SCL 22, 0x76), potentiometer wiper on GPIO 34,
SPI OLED (CS 5, DC 16, RES 17).

**Never commit passwords.** `.gitignore` is included. Type `FORGET` before you return the kit.

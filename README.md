# Team 26 Project: Poll Response Collection System

This project is an autonomous polling station that can collect responses from individuals passing through an area. The system uses a PIR motion sensor to sense when an individual passes by and display a question to be answered. A respondant can use either of the two buttons to submit a yes or a no answer to the system. That ESP32 then packages the important information into a json message publishes it to an EMQX Cloud broker using MQTT over TLS on port 8883. A laptop can use Node-RED to subscribe to the MQTT topic in order to recieve the responses live. Using these it can draw a live dashboard of the collected data and write it to a CSV file to be stored locally and accessed by the team.

```
PIR motion sensor -> Display activates -> Respondant selects yes or no -> ESP32 packages response into JSON -> Wi-Fi/TLS/MQTT:8883--> EMQX Cloud MQTT Broker --> Node-RED (dashboard + csv file)
```
## Implemented Features in the program
- Motion Detection using a PIR motion sensor that can detect when an individual passes by
- Interactive format that allows users to directly and physically respond to the system using the provided buttons
- Cloud communication to an EMQX Cloud broker using MQTT over TLS
- Stored WiFi and MQTT credentials in NVS

## Hardware needed
- ESP32 Devkit v1
- PIR motion sensor
- OLED display
- Push buttons (2)
- A device to upload the project onto the ESP32 and run node-red

## Software needed
- VS Code
- ESP32 Devkit v1 drivers
- PlatformIO extension for VS Code
- Node-Red
- EMQX Cloud

## In order to run this program
1. Open this folder in VS Code with PlatformIO. Build once to download the libraries.
2. Ensure that the pins the parts are plugged into match the pins specified in iot_pins.h
3. Upload, open the Serial Monitor (115200). On first boot, type your Wi-Fi and HiveMQ
   credentials when asked. They are stored in NVS flash, not in the code.
4. Node-RED: import `nodered/flows.json`, set the broker host and credentials, deploy, open
   http://localhost:1880/dashboard

Serial commands: at startup `PROVISION` / `FORGET` (3 s window, press EN to reboot);
while running
- `HELP`: Display a list of the available commands
- `STATUS`: Display the WiFi and MQTT stats
- `SENDYES`: Publish a yes response to test the system
- `SENDNO`: Publish a no response to test the system
- `PROVISION`: Re enter WiFi and MQTT credentials
- `FORGET`: Erases credentials stored on the ESP32.

Wiring:
- `D22`: Yes Button
- `D4`: No Button
- `D15`: PIR Motion Sensor
- `D18`: SCK port on OLED
- `D23`: SDA port on OLED
- `TX2`: RES port on OLED
- `RX2`: DC port on OLED
- `D5`: CS port on OLED

Topics:
- `iot/T26/response`: Provides a JSON of information of the following. seq: the incrementing message ID, station_id: the manually set ID of the polling station, response: the selected answer, uptime_s: the device uptime in seconds, and timestamp: the date and time of the response

- `iot/T26/status`: Provides a repeating heartbeat status and information on whether the device is running and what time the status was sent.
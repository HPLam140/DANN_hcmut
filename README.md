# FarmLAN v3 · Seven-parameter soil monitoring

This package contains the ESP32-C3 node, NodeMCU-32S gateway and Windows laptop server. The soil node queries one RS485 Modbus RTU probe and sends its reply or a diagnostic over LoRa. FarmLAN v2 DHT11 records remain readable. Use one node at a time because these sketches share a radio address.

**Your probe has no confirmed wiring or register table yet.** The initial settings are a read-only trial. The dashboard labels values as unverified until you explicitly confirm their meaning. Use the simulator with no hardware if the wiring is still uncertain.

## Quick demo without hardware

Extract the entire ZIP. Install Python 3.10+ if necessary. Double-click TEST_DEMO.bat or run `python server.py --demo`. Visit http://127.0.0.1:8001/ and click **Request reading**. The simulator checks for commands every two seconds and uploads every 15 seconds. It uses a temporary database. Ctrl+C stops it.

## Set up the real system

1. **Laptop.** Stop the old server with Ctrl+C. Keep its folder as a backup. To preserve your readings and token, copy the old data folder beside the new server.py before starting v3. Connect the laptop and gateway to the same trusted Wi-Fi network or private hotspot. The ESP32 needs 2.4 GHz. The network must allow clients to reach each other.
2. **Start the server.** Open CMD in the extracted FarmLAN_v3 folder. Run `python server.py` or double-click START_SERVER.bat. Choose the laptop Wi-Fi IPv4 from ipconfig. If you specify an address with `python server.py --ip 192.168.1.196`, replace the example with your current laptop IPv4. Allow Python on your private network. Keep the laptop awake and this console open. The laptop dashboard is http://127.0.0.1:8000/. Only the health check is readable by other devices over Wi-Fi.
3. **Gateway settings.** The real server writes GatewayPacket/ServerConfig.h and SD_SETUP/config/server.json. You can also create them offline with `python make_config.py --ip 192.168.1.196` using your current IP. Never publish either file or data/upload.key. Leave your working SD /config/wifi.json in place or see the example below. Power off before handling the card. To use the portable settings, copy SD_SETUP/config/server.json to /config/server.json on the gateway card and restart it.
4. **Flash the gateway.** Open GatewayPacket/GatewayPacket.ino after generating settings, select NodeMCU-32S and upload. Keep full flash erase disabled to preserve the last working Wi-Fi profile. The existing HSPI SD wiring is unchanged. You should see sd_mounted, server=<laptop IP>:8000, Wi-Fi and LoRa status in Serial Monitor at 115200. The gateway checks in every 10 seconds. Gateway online confirms the laptop connection only.
5. **Flash the soil node.** Check wiring below. Open SoilNode/SoilNode.ino, select ESP32C3 Dev Module and set USB CDC On Boot to Enabled. Upload to the C3 only. Serial Monitor uses 115200 baud and Newline. This replaces SoilNodeCheck. The new sketch automatically attempts a read after about five seconds and every 20 seconds thereafter. LoRa initialization alone does not prove that a probe is responding.
6. **Check a fresh reading.** Click Request reading. A successful request should produce a gateway READ_NOW log, node Modbus TX and RX, a LoRa requested packet, gateway http_ack and a new row marked Dashboard. On the LCD select Node and press SET to view data. The two soil screens rotate every 3.5 seconds. NEXT goes to older records. SET requests a fresh reading. TEST marks an unverified profile. GPIO9 stays free for BOOT on the C3. The legacy LED command is for the older DHT11 node only.
7. **Verify before using data.** Check the exact unit's register map, units and output variant with its supplier. Use the commands below. A valid CRC confirms frame integrity only. A plausible number can still be the wrong field or scale.

### Changing networks

Keep using the same data folder. When the laptop address changes, restart the v3 server with its new address, copy the regenerated SD_SETUP/config/server.json onto the powered-down gateway's card and restart the gateway. Update /config/wifi.json if the network credentials changed. No reflash is needed after the initial v3 firmware installation when the SD override is used.

Example /config/wifi.json with placeholders

```json
{"ssid":"YourPrivateHotspot","password":"ReplaceWithYourPassword"}
```

The gateway checks /config/server.json at boot. A valid card file overrides the compiled header. A malformed file disables uploads until corrected and restarted. If the file is absent, the compiled header is used. The gateway can compile without ServerConfig.h and log locally without a server configuration. If both are absent it displays Check server.json. Insert the configured card before boot. Removing a working card after boot leaves the active server settings in RAM.

HTTP uses a shared Bearer key over the private LAN. It is unencrypted. Keep the hotspot private, avoid campus guest networks and do not forward port 8000. The LoRa packet format has no cryptographic authentication. This is a local demo for one gateway and one node.

## Connections

Disconnect power before rewiring. Connect the correct antennas before enabling either radio. The radio configuration carries over your 921.4 MHz demo settings. Check permitted radio operation for your location.

### WeAct ESP32-C3 Core and the linked SCM auto-direction board

| WeAct pin | Connection |
|---|---|
| 3V3 | SCM VCC and radio VCC |
| GND | SCM GND and radio GND |
| GPIO21 / TX0 | SCM TXD |
| GPIO20 / RX0 | SCM RXD |
| GPIO4, 5, 6, 7 | M24 SCK, MISO, MOSI, NSS respectively |
| GPIO1, 3, 10 | M24 BUSY, DIO1, RST respectively |

The named SCM board labels TXD and RXD from the microcontroller's perspective. Use TXD to TXD and RXD to RXD. Its automatic direction circuit requires no DE or RE wire. GPIO20 and GPIO21 are assigned to Serial1. The console uses native USB CDC. Do not connect a 5 V UART output to the C3.

**Probe side.** Verify that your purchased version uses RS485 and Modbus RTU. The listing also covers analog versions. Confirm the actual probe's power pair, polarity, A and B wires from its own label or manual. Wire colors and the earlier inconsistent T1 measurements are insufficient. The SCM screw block has A+, B− and ground. None supplies power. Use a regulated supply that meets your exact probe's voltage and current requirements. Your listing gives 4.5–30 V DC. If confirmed for your unit, a separate regulated 5 V supply is within that range. Check voltage at the probe under load. For this non-isolated setup connect the verified supply negative and logic ground to the common reference. Connect confirmed data A and B to A+ and B−. Do not apply power to unknown terminals. Leave R0 open for initial short bench testing.

### NodeMCU-32S gateway

| Function | GPIO |
|---|---|
| Radio SCK, MISO, MOSI, NSS | 18, 19, 23, 27 |
| Radio BUSY, DIO1, RST | 25, 26, 14 |
| SD SCK, MISO, MOSI, CS | 13, 34, 4, 33 |
| LCD SDA, SCL | 21, 22 |
| MODE, SET, NEXT | 32, 17, 16 |

## Read-only serial diagnostics

All arguments are decimal. The Serial Monitor baud stays at 115200 even when testing a different probe baud. The default probe trial uses 9600 baud, 8N1, device 1, function 03. If your manual specifies parity or different stop bits, change framing in SoilNode/Node.cpp and rebuild.

| Command | Effect |
|---|---|
| status | Show radio status and active profile |
| sample | Perform a fresh read. During normal operation this also sends a regular packet to the gateway. It does not bypass the gateway's five-minute schedule. |
| pause | Suspend automatic readings and live radio handling for bench tests |
| check | Try one-word reads at offsets 0 and 18, functions 03 and 04, at 9600, 4800 and 2400 on the selected ID. Stops at first successful read and leaves the active profile unchanged. Use only with your own single probe. |
| read 9600 1 3 0 7 | Try seven holding registers starting at offset 0. This command prints raw words and leaves settings unchanged. |
| profile block 9600 1 3 | Select contiguous registers, pH in tenths |
| profile block100 9600 1 3 | Select contiguous registers, pH in hundredths |
| profile split 4800 1 3 | Select the split register layout with the specified baud, ID and function |
| resume | Re-enable automatic reads and radio handling after pausing |
| confirm | Mark the active profile as checked by the user only after a plausible sample and manual verification against the supplier's table |
| unconfirm | Remove the user verification flag |
| loop | UART-only test. With power off disconnect the SCM and jumper GPIO20 to GPIO21. Power up, send pause, then loop. Power off to remove the jumper before reconnecting the SCM. |

Profiles use the syntax `profile <block|block100|split> <baud> <id> <3|4>`. The settings are saved on the C3, without changing sensor memory. Selecting any profile clears the verification flag. Run sample while paused to test the selected profile and resume to reconnect. If a read-only trial succeeds, confirm all seven addresses and scales before trusting them. No serial command writes Modbus registers.

| Parameter | block / block100 offset | split offset | Trial conversion |
|---|---:|---:|---|
| Soil moisture | 0 | 18 | Divide by 10 for % |
| Soil temperature | 1 | 19 | Signed 16-bit, divide by 10 for °C |
| Conductivity | 2 | 21 | Assume µS/cm per count |
| pH | 3 | 6 | Divide by 10 on block, 100 on block100 and split |
| Nitrogen | 4 | 30 | Assume mg/kg |
| Phosphorus | 5 | 31 | Assume mg/kg |
| Potassium | 6 | 32 | Assume mg/kg |

These are candidate profiles. The actual probe may use a different layout. Register values are preserved in canonical order M, T, EC, pH, N, P, K. The split profile uses four successive reads, so samples are not perfectly simultaneous. Do not interpret an NPK output as a calibrated lab measurement. Zero NPK is retained as a possible below-range result. The listing starts at 1 mg/kg.

### Troubleshooting

| Result | What to do |
|---|---|
| no_reply or empty RX | Check supply under load, correct terminal identification, polarity, sensor ID, baud, serial framing and RS485 variant. Verify SCM TXD to 21 and RXD to 20. |
| crc or frame | Check electrical noise, framing, connection and the presence of another master. |
| exception | A device answered. Check the reported exception code and requested function and register range. |
| range | Raw words are preserved. Check the layout and scaling, especially pH. |
| LoRa TX but no gateway RX | Check antennas, shared radio settings and that both updated sketches were flashed. |
| Poll 401 | Regenerate settings from the active server folder and refresh the gateway SD override. |
| Gateway online but readings missing | Confirm node reports and gateway RX. Press Request reading for an immediate check. |
| LAN unreachable | Test the printed /health URL from another hotspot client. Check IP, Windows private firewall and hotspot client isolation. |
| Dashboard still shows air | Verify the new node firmware and newest upload. Previous DHT11 rows stay in history. Backlogged files may arrive later. |

## Data behavior

- New packets use version 2 on the radio, with 39 bytes per automatic reading and 47 per requested reading. The previous 20-byte commands and 20/28-byte DHT11 packets remain supported by the gateway.
- Each soil sample contains the profile, verification flag, ID, baud, function, result code and register words. The dashboard shows a blank value for a failed reading. It keeps complete raw words for valid and out-of-range responses. Incomplete reads and exceptions have no measurement values.
- The gateway queues the first regular packet immediately. Every 300 seconds it queues the latest new regular sample up to 45 seconds old or waits for a fresh one. This includes diagnostic reports. Intermediate packets go into /readings/<day>/local.jsonl if the card is working. Requested readings upload independently. A button press or dashboard command does not reset the automatic timer.
- The gateway polls every 10 seconds. The server marks a gateway offline after 35 seconds without a poll. Requests expire after 60 seconds. A matching requested reading must echo the radio command identity and carry the dashboard request ID. Retries use the same sample. Commands are temporary across server restarts.
- Uploads remain in pending until the laptop commits the record and replies with the matching ID. Previously accepted uploads move to sent after a duplicate acknowledgment. The fallback queue without a card holds eight pending records in RAM. Data in RAM does not survive a reset.
- The laptop keeps data/readings.sqlite3 and data/upload.key. Stop the server before copying data for backups. The dashboard shows 60 uploads in arrival order. CSV exports all records, raw values, diagnostics and UTC timestamps. The dashboard uses Vietnam time. Without Internet time sync the gateway records uptime.

## Build and tests

Compiled with Arduino-ESP32 3.3.12, RadioLib 8.0.0, ArduinoJson 7.4.3 and hd44780 1.3.2. Install RadioLib for the node. Install all three libraries for the gateway. HTTPClient, Preferences, SD, SPI and WiFi are part of the ESP32 core. The server uses Python 3.10 or later and the standard library.

Run `python -m unittest -v` from the project folder. The tests use temporary SQLite databases and local HTTP servers. The C++ tests in test_schedule.cpp and tests/packet_test.cpp run on a laptop with a C++17 compiler. Add ArduinoJson 7's src folder to the include path for packet_test.cpp. Its JSON output is the fixture in tests/soil_vectors.jsonl. Tests cover synthetic replies, errors, persistence and timing. Physical probe communication, LoRa range and measurement accuracy still require bench verification.

## References for identification only

- [SCM UART module connections and R0 jumper](https://protosupplies.com/product/scm-ttl-to-rs-485-interface-module/)
- [Example contiguous register sequence, Sumtech S-7N1-485](https://www.sumtech.co.th/manual/S-7N1-485.pdf)
- [Example split register sequence, section 4.3](https://5.imimg.com/data5/SELLER/Doc/2024/6/425242237/RI/SN/DN/134376987/7-in-1-integrated-soil-sensor.pdf)

The example probe manuals do not establish your probe's electrical rating, wire colors, address or units.

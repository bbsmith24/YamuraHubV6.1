## YamuraLog Hub
Control for YamuraLog sensor network. Start/Stop logging, save log file to microSD, handle FTP communications with data viewer

## Hardware
- Teensy 4.1. Log files go to its built-in microSD slot (4-bit SDIO, `SD.begin(BUILTIN_SDCARD)`), not the display's SD slot.
- Waveshare SN65HVD230 CAN tranciever
- Hosyond 4" 320x480 display (with built in microSD card slot)
- Adafruit Airlift

## Required Libraries
This is a Visual Code/Platform IO project, I don't recommend using Arduino IDE for this, although the code did start there.
Install these libraries:

- `WiFiNINA - Adafruit fork`
- `SPI`
- 'TFT_eSPI'
- 'FlexCan_T4'
- 'ArduinoJson'

## Usage

1. Open `WiFiSecrets.h`.
2. Replace the WiFi credentials:
   - `YOUR_SSID`
   - `YOUR_WIFI_PASSWORD`
3. Replace the FTP server details:
   - `FTP_SERVER`
   - `FTP_USER`
   - `FTP_PASS`
   - 'FTP_PATH'
4. Adjust pin definitions in main.h as needed:
5. Build and upload to Teensy 4.1.
6. For full debug messages, uncomment #define DEBUG_EXTRA_VERBOSE. Use #define DEBUG_VERBOSE for more serious(?) messages
7. Open Serial Monitor at `115200` baud.

## Configuration (SD `config.ini`)

The values in `WiFiSecrets.h` are compiled-in **defaults**. If a `config.ini`
file is present at the top level of the SD card, its fields override those
defaults at boot, and its `[drivers]` section fills the Select Driver menu.
Copy `config.ini.sample` to the card as `config.ini` and edit it. Any field you
omit keeps its compiled default. This keeps real credentials off committed
source. See `Config.h` for the format.

## Log uploads

The hub sends each log to an FTP server on the tablet at about 25 KB/s, so a typical
500 KB autocross log takes about 20 seconds. If a send fails, it tries up to 12 times:

- **Resume:** a retry sends only what the server doesn't have yet. If the server
  can't resume, the retry starts over.
- **WiFi restart:** after every second failed try, the AirLift is restarted.
- **Size check:** `Result OK` means the server confirmed the file and, if it can
  report sizes, that its size matches the log.

### Upload test procedure

Not yet run on hardware. Repeat it for each tablet and FTP server app you use
(FileZilla Server, the iPad's app and so on), since they may differ in what they
support. Use a log of at least 500 KB, so there's time to interrupt it.

| # | Do this | Expect |
|---|---|---|
| 1 | Send a log with nothing in the way | `Result OK` on the first try, in about 20 s for 500 KB |
| 2 | Send a log, and unplug the hotspot at about 50% for 20 s | An error, then a retry whose percentage carries on from about where it stopped, then `OK` |
| 3 | As 2, but unplug it at about 90% | As 2, with only the last part sent again |
| 4 | As 2, but leave it unplugged for 90 s | Several tries, `Restarting WiFi...` after every second one, then `OK` once the hotspot is back |
| 5 | As 2, but stop the FTP server app instead, then start it again | As 2 |
| 6 | Send a log whose name is already on the tablet from a different log | The old file is replaced |

After each test, compare the file's size on the tablet with the one on the SD card, and
open it in YamuraView.

Note the server app, the hub's signal on the hotspot's screen, the number of tries and
any error text. What the errors mean:

| Message | Meaning |
|---|---|
| `write failed at X/Y bytes` | The link dropped during the transfer |
| `FTP/WiFi connection failed` | Couldn't join the hotspot, or reach or log in to the FTP server |
| `Data connection failed` | Logged in, but the server didn't open the transfer: check the tablet is awake |
| `resume refused, starting over` | This server can't resume. The next try sends the whole file |
| `server has X of Y bytes` | The file arrived short. If it repeats on every try, the server app is reporting sizes wrongly |

## Notes

- To log anything, you need at least 1 YamuraLog node (GPS, IMU, A/D), appropriate CAN cables and terminators.

## PlatformIO

A `platformio.ini` file is included for Teensy 4.1 builds (`env:teensy41`).
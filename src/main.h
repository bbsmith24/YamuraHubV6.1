#include <Arduino.h>
//#include "WiFiSecrets.h"  // Contains SSID and PASSWORD definitions
#include <SPI.h>
#include <SD.h>
#include <WiFiNINA.h>
#include "FTPClient.h"
#include <TFT_eSPI.h>     // https://github.com/Bodmer/TFT_eSPI Graphics and font library for ST7735 driver chip
#include "Free_Fonts.h"  // Include the header file attached to this sketch
#include "TFTMenu.h"    // Menuing system for TFT display and buttons
#include <FlexCAN_T4.h>  // CAN-FD https://github.com/tonton81/FlexCAN_T4
#include <TimeLib.h>

// debug to serial levels
//#define DEBUG_VERBOSE
//#define DEBUG_EXTRA_VERBOSE

// WiFi SPI pin configuration for Teensy 4.1 with WiFiNINA shield
#define WIFI_SPI_MOSI_PIN  11  // SPI MOSI used by WiFi module
#define WIFI_SPI_MISO_PIN  12  // SPI MISO used by WiFi module
#define WIFI_SPI_SCK_PIN   13  // SPI SCK used by WiFi module
#define SPIWIFI_SS          5  // Airlift CS pin on Teensy (reverted to working pin)
#define ESP32_RESETN        6  // Airlift reset pin on Teensy
#define SPIWIFI_ACK         9  // Airlift busy/IRQ pin on Teensy
#define ESP32_GPIO0        -1  // GPIO0 pin not used in this wiring
// SD card: Teensy 4.1 built-in microSD slot (4-bit SDIO, SD.begin(BUILTIN_SDCARD)) -
// no chip select, and the display's own SD slot is not used. Pin 3 is now free.

// TFT display pin configuration for Teensy 4.1 (SPI shared with the AirLift)
#define TFT_MOSI 11
#define TFT_MISO 12
#define TFT_SCLK 13
#define TFT_CS   15   // TFT chip select control pin
#define TFT_DC    2   // Data Command control pin (to RS pin)
#define TFT_RST   4   // Reset pin (to RST pin)

// Button pin definitions
#define BUTTON_0 16
#define BUTTON_1 17
#define BUTTON_2 18

// indicator LED pin definition
#define RECORDING_LED 21
#define GPS_STATUS_LED 22

// main menu
#define DISPLAY_MENU 0
#define SELECT_DRIVER 1
#define START_LOGGING 2
#define SEND_FILE 3
#define GET_FILE 4
#define CHANGE_SETTINGS 5
#define DELETE_LOG_FILES 6
#define DELETE_ALL_FILES 7
#define LIST_FILES 8
#define SEND_LAST_FILE 9
#define SELECT_FTP_PORT 10
#define SELECT_DEBUG 11

// Max upload attempts per send. The data connection can drop early on a marginal
// link (e.g. bridged through the hotspot); WiFi stays up across these retries so
// they are fast, and a clean start usually gets the whole file within a few.
#define FTP_SEND_MAX_ATTEMPTS 12

// current state of logger
int deviceState = 0;
bool logData = false;
char sendLogFileName[64];  // holds "/<driverPrefix>NNN.yl5"; 64 = SD MAX_FILENAME_LEN
bool gpsStatus = false;
int gpsSIV = 0;
// GPS LED goes off when no GPS frame (0x50) has arrived for this long - the GPS-RTK node sends
// nothing without a fix, and a node that drops off the bus sends nothing either
#define GPS_LED_TIMEOUT_MS 3000
volatile uint32_t lastGpsFrameMs = 0;
char outStr[512];
bool debugDisplay = false;  // when true, the Sending screen shows WiFi/FTP credentials
bool sdReady = false;       // a card is in the slot and mounted (see SDCardCheck)
#define SD_POLL_MS 500      // how often the card is checked while idle or logging
int progressY = 0;          // TFT y-position for the live upload-progress line
unsigned long currentMillis = 0;
// CAN setup
#define ARB_BAUD 500000
#define FD_BAUD  500000
//
// sample freq defines (value is sample rate in ms)
//
#define SAMPLE_1000Hz    1
#define SAMPLE_500Hz     2
#define SAMPLE_250Hz     4
#define SAMPLE_200Hz     5
#define SAMPLE_125Hz     8
#define SAMPLE_100Hz    10
#define SAMPLE_50Hz     20
#define SAMPLE_25Hz     40
#define SAMPLE_20Hz     50
#define SAMPLE_10Hz    100
#define SAMPLE_1Hz    1000

#define TIMER_1000000HZ 1
#define TIMER_100000HZ 10
#define TIMER_10000HZ 100
#define TIMER_1000HZ 1000
#define TIMER_100HZ 10000
#define TIMER_10HZ 100000
#define TIMER_1HZ 1000000
//
// timestamp structure (used by all)
//
union TimeStamp
{
  uint32_t timestamp;
  uint8_t byteBuffer[4];
} timeStampData;

//
// 0x10 HUB structures
// no structure, sends current millis value as heartbeat at regular intervals

//
// 0x30-0x3F A2D mask message - layout in YamuraLog_Common (AD_Mask_Data):
//   timestamp (4) | analog mask (1) | digital mask (1) | digital bits (1) | analog values (2 each)
// Its length depends on the analog ports in use, so it is logged as a length-prefixed record
// (LogWriteRecord, 0xE0) of exactly AD_MASK_LEN bytes - the CAN FD frame arrives padded.
// (Before this, nodes sent a fixed 21-byte AD_v2 message, logged as record type 0x30-0x3F.)
//
#define AD_MASK_HEADER_SIZE 7
#define AD_MASK_OFFSET_ANALOG 4    // byte offsets in the message
#define AD_MASK_OFFSET_DIGITAL 5
#define AD_MASK_OFFSET_BITS 6
inline uint8_t AD_MASK_LEN(uint8_t analogMask)
{
  return AD_MASK_HEADER_SIZE + 2 * __builtin_popcount(analogMask);
}
//
// IMU structures
//
#define IMU_SIZE 16
struct __attribute__((packed)) IMU_Structure
{
  unsigned long timestamp;   // 1*4 =  4 bytes
  float accel[3];            // 3*4 = 12 bytes
                             // --------------
                             // 16 total bytes
};
union IMU_Data
{
  IMU_Structure dataStructure;
  uint8_t dataBuffer[IMU_SIZE];
} imuData;
// accel + gyro - same CAN id (0x40) as accel-only, told apart by message length.
// Logged with record type 0x41 (the log has no length field).
#define IMU_GYRO_SIZE 28
#define IMU_GYRO_LOG_ID 0x41
struct __attribute__((packed)) IMU_Gyro_Structure
{
  unsigned long timestamp;   // 1*4 =  4 bytes
  float accel[3];            // 3*4 = 12 bytes, g
  float gyro[3];             // 3*4 = 12 bytes, deg/s
                             // --------------
                             // 28 total bytes
};
union IMU_Gyro_Data
{
  IMU_Gyro_Structure dataStructure;
  uint8_t dataBuffer[IMU_GYRO_SIZE];
} imuGyroData;

//
// GPS structures
//
#define GPS_SIZE 28
struct __attribute__((packed)) GPS_Structure
{
  uint32_t timestamp;        // 4 bytes
  uint16_t gpsYear;          // 2
  uint8_t gpsMonth;          // 1
  uint8_t gpsDay;            // 1
  uint8_t gpsHour;           // 1
  uint8_t gpsMinute;         // 1
  uint8_t gpsSecond;         // 1
  int32_t latitude;          // 4
  int32_t longitude;         // 4
  int32_t course;            // 4
  int32_t speed;             // 4
  uint8_t SIV;               // 1
};
union GPS_Data
{
  GPS_Structure dataStructure;
  uint8_t dataBuffer[GPS_SIZE];
} gpsData;
// extended GPS - same CAN id (0x50) as the basic message, told apart by length.
// Logged with record type 0x51 (the log has no length field).
#define GPS_EX_SIZE 38
#define GPS_EX_LOG_ID 0x51
struct __attribute__((packed)) GPS_Ex_Structure
{
  GPS_Structure base;        // 28 bytes - same layout as the basic message
  uint32_t iTOW;             //  4 bytes - GPS time of week of the fix, ms
  uint32_t hAcc;             //  4 bytes - horizontal accuracy estimate, mm
  uint8_t fixType;           //  1 byte  - 0 none, 2 2D, 3 3D, 4 GNSS + dead reckoning, 5 time only
  uint8_t carrSoln;          //  1 byte  - RTK: 0 none, 1 float, 2 fixed
                             // --------
                             // 38 total bytes
};
union GPS_Ex_Data
{
  GPS_Ex_Structure dataStructure;
  uint8_t dataBuffer[GPS_EX_SIZE];
} gpsExData;
// GPS-RTK node status (CAN 0x51, inside the GPS range): its ESP32 NTRIP bridge's state, once a
// second - layout in YamuraLog_Common (RTK_Status_Structure). Logged as a length-prefixed record
// (0xE0) - not as record type 0x51, which is the extended GPS record.
#define RTK_STATUS_ID   0x51
#define RTK_STATUS_SIZE 20

//
// Tire temp structures
//
#define IR_SIZE 64
struct __attribute__((packed)) IR_Structure
{
  unsigned long timestamp;   //  1*4 =  4 bytes
  uint8_t tempVal[60];       // 60*1 = 60 bytes
                             // ------------
                             // 64 total bytes
};
union IR_Data
{
  IR_Structure dataStructure;
  uint8_t dataBuffer[IR_SIZE];
} irData;

//
// Shock structures
// not defined yet

//
// WheelSpd structures
//
#define SPEED_SIZE 8
struct __attribute__((packed)) SPEED_Structure
{
  unsigned long timestamp;   // 1*4 =  4 bytes
  unsigned long speedVal;    // 1*4 =  4 bytes
                             // ------------
                             //        8 total bytes
};
union SPEED_Data
{
  SPEED_Structure dataStructure;
  uint8_t dataBuffer[SPEED_SIZE];
} speedData;

IntervalTimer timer;
IntervalTimer timer2;
//
// 0x90 RPM structures
// same layout as YamuraLog_Common RPM_Data; logged with record type 0x90
//
#define RPM_SIZE 12
struct __attribute__((packed)) RPM_Structure
{
  uint32_t timestamp;        // 4 bytes - hub time (ms) of the latest tach pulse
  uint32_t periodUs;         // 4 bytes - averaged time between tach pulses (us), 0 = engine stopped
  uint16_t rpm;              // 2 bytes - engine rpm
  uint8_t  shiftState;       // 1 byte  - 0 off, 1 shift light on, 2 redline (flashing)
  uint8_t  reserved;         // 1 byte
                             // ------------
                             //       12 total bytes
};
union RPM_Data
{
  RPM_Structure dataStructure;
  uint8_t dataBuffer[RPM_SIZE];
} rpmData;

//
// 0xA0-0xA1 hardwired OBD-II node (YamuraNode_OBDII) - layouts in YamuraLog_Common
// (OBD_Reading_Data, OBD_Status_Data). Both are 12 bytes and logged as they arrive, with the
// CAN id as the record type: 0xA0 OBD reading (same layout as 0xB0), 0xA1 status
//
#define OBD_READING_ID 0xA0
#define OBD_STATUS_ID  0xA1
#define OBD_RECORD_SIZE 12

//
// 0xB0-0xB2 Bluetooth node (YamuraNode_BT) - layouts in YamuraLog_Common (BT_OBD_Data,
// BT_TPMS_Data, BT_STATUS_Data). All three are 12 bytes and logged as they arrive, with the
// CAN id as the record type: 0xB0 OBD reading, 0xB1 TPMS reading, 0xB2 link status
//
#define BT_OBD_ID    0xB0
#define BT_TPMS_ID   0xB1
#define BT_STATUS_ID 0xB2
#define BT_RECORD_SIZE 12

//
// node configuration over CAN - same as YamuraLog_Common (Node_Hello_Structure, AD_Config_Message):
//   node -> hub: hello on NODE_HELLO_BASE + node id, every 5 s: type, firmware version, CRC of the
//                configuration it runs (little endian), source (0 defaults, 1 stored)
//   hub -> node: configuration on NODE_CONFIG_BASE + node id: type, reserved, rate (ms, LE),
//                8 port modes, CRC of rate + modes (LE), 2 padding - 16 bytes
// The hub sends a configuration when the node's CRC differs from config.ini, and not while logging.
//
#define HUB_METADATA_ID 0x10      // CAN id of the hub's own log records (0xE0): channel metadata text
#define NODE_CONFIG_BASE 0x600
#define NODE_HELLO_BASE  0x700
#define NODE_MSG_HELLO  1
#define NODE_MSG_CONFIG 2
#define NODE_HELLO_SIZE 8
#define AD_CONFIG_MSG_SIZE 16
// GPS-RTK node (0x50): [gpsrtk] text in 64-byte frames - same as YamuraLog_Common
//   part: type, count (1-60), offset (LE), text      end: type, 0, length (LE), CRC (LE)
// hello configSource NODE_CONFIG_NO_BRIDGE: no ESP32 answering, so nothing is sent
#define GPSRTK_NODE_ID          0x50
#define NODE_MSG_CONFIG_PART    3
#define NODE_MSG_CONFIG_END     4
#define NODE_CONFIG_NO_BRIDGE   2
#define RTK_CONFIG_PART_HEADER  4
#define RTK_CONFIG_PART_DATA    60
#define RTK_CONFIG_FRAME_SIZE   64
inline uint16_t NodeConfigCrc(const uint8_t *data, size_t length)
{
  uint16_t crc = 0xFFFF;
  for(size_t idx = 0; idx < length; idx++)
  {
    crc ^= (uint16_t)data[idx] << 8;
    for(int bit = 0; bit < 8; bit++)
    {
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
  }
  return crc;
}

//#endif
File root;
// function prototypes
void MainMenu();
void SelectDriverMenu();
void StartLogging();
void SelectLogFile();
int CountFiles(File dir);
void LoadLocalFileMenu(File dir, TFTMenu::MenuChoice *filesMenu);
void StopLogging();
void SendFileMenu();
void GetFileMenu();
void ChangeSettingsMenu();
void SendHeartbeat();
void CAN_A2DMessage(const CANFD_message_t &msg);
void CAN_AccelMessage(const CANFD_message_t &msg);
void CAN_GPSMessage(const CANFD_message_t &msg);
void CAN_GpsRtkStatus(const CANFD_message_t &msg);
void CAN_TireIRMessage(const CANFD_message_t &msg);
void CAN_ShockMessage(const CANFD_message_t &msg);
void CAN_WheelSpeedMessage(const CANFD_message_t &msg);
void CAN_RPMMessage(const CANFD_message_t &msg);
void CAN_CANMessage(const CANFD_message_t &msg);
void CAN_BTMessage(const CANFD_message_t &msg);
void CAN_NodeHello(const CANFD_message_t &msg);
void SendGpsRtkSettings(uint16_t nodeCrc, uint8_t configSource);
void WriteChannelMetadata();
void ShowGPSStatus(bool gpsActive, int gpsSIV);
int  GetNextLogFileIdx();
void SelectLocalFile(char *selectedFile);
void SendFileMenu();
void ListFiles(File dir);
void ListFilesMenu();
void DeleteAllFiles(File dir);
void DeleteLogFiles(File dir);
void SendFile(char* fileNameToSend);
void SelectFtpPort();
void SelectDebugDisplay();
void UploadProgressTFT(size_t sent, size_t total);
void DateTimeProvider(uint16_t* date, uint16_t* time);
bool SDCardCheck(bool force = false);
bool SDCardCheckIdle();
bool RequireSDCard();
void SDCardLostDuringLogging();
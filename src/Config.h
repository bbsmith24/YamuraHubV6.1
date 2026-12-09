#ifndef CONFIG_H
#define CONFIG_H

#include <Arduino.h>

// Runtime configuration for the YamuraLog hub.
//
// The effective WiFi/FTP settings below are seeded from the compiled defaults in
// WiFiSecrets.h and then, if a /config.ini file exists on the SD card, overridden
// per-field by that file at boot. The [drivers] section of the same file fills
// the driver list used by SelectDriverMenu.
//
// config.ini format (sections and keys are case-insensitive):
//
//   [wifi]
//   ssid=YamuraLog
//   password=PeteAron
//
//   [ftp]
//   server=192.168.4.2
//   user=ftpuser
//   pass=ZoeyDora48375
//   path=/
//   port=21
//
//   [time]
//   utc_offset=-4      ; local = UTC + offset, in hours (EDT -4, PST -8, IST 5.5)
//
//   [logging]
//   prealloc_mb=64     ; log file space reserved up front, in MB (0 = off)
//
//   [drivers]
//   Pete
//   Aron
//   Zoey
//
// Lines starting with '#' or ';' are comments. Under [drivers], each non-empty
// line is one driver name.

#define CFG_STR_LEN     64   // capacity of each WiFi/FTP field (incl. null)
#define CFG_MAX_DRIVERS 24   // maximum drivers read from config.ini
#define CFG_DRIVER_LEN  32   // capacity of each driver name (incl. null)

// Effective settings (defaults from WiFiSecrets.h, overridden by config.ini).
// Named to match prior use in FTPClient.cpp.
extern char SSID[CFG_STR_LEN];
extern char PASSWORD[CFG_STR_LEN];
extern char FTP_SERVER[CFG_STR_LEN];
extern char FTP_USER[CFG_STR_LEN];
extern char FTP_PASS[CFG_STR_LEN];
extern char FTP_PATH[CFG_STR_LEN];
extern int  FTP_PORT;

// Offset of local time from UTC, in SECONDS (local = UTC + offset). GPS time is
// UTC; this is added when setting the system clock so SD file timestamps are
// local. Default 0. Set via [time] utc_offset (hours) in config.ini.
extern long UTC_OFFSET_SECONDS;

// Log file pre-allocation, in MB. Before logging starts this much contiguous
// space is reserved for the new log file, so the SD card never has to allocate
// clusters (FAT updates) mid-run; the file is truncated to the real length when
// logging stops. 0 disables it. Capped at CFG_MAX_PREALLOC_MB (FAT32 4 GB file
// limit). Set via [logging] prealloc_mb in config.ini.
#define CFG_DEFAULT_PREALLOC_MB 64
#define CFG_MAX_PREALLOC_MB     4095
extern uint32_t LOG_PREALLOC_MB;

// Driver list loaded from the [drivers] section, and the current selection.
extern char driverNames[CFG_MAX_DRIVERS][CFG_DRIVER_LEN];
extern int  driverCount;
extern char currentDriver[CFG_DRIVER_LEN];

// A2D node configuration, from [ad0] ... [ad15] (A2D node n = CAN id 0x30 + n):
//
//   [ad0]
//   rate_ms=10                                  ; sample interval, 1-1000 ms
//   A0=analog, Throttle, %, 0, 1023, 0, 100     ; mode first: analog, digital or off
//   A4=digital, Brake Light
//
// Only the mode (the first field) is used here - the name, units and scaling after it are for the
// viewer. Ports that aren't listed are off. A node with no section keeps its own configuration.
#define CFG_AD_NODES 16
#define CFG_AD_PORTS 8
#define CFG_AD_PORT_OFF     0          // same values as AD_PORT_xx in YamuraLog_Common
#define CFG_AD_PORT_ANALOG  1
#define CFG_AD_PORT_DIGITAL 2
#define CFG_AD_DEFAULT_RATE_MS 10
#define CFG_AD_TEXT_LEN 96             // a port's config.ini text (mode, name, units, scaling)
struct AdNodeConfig
{
    bool     present;                  // config.ini has a section for this node
    uint16_t rateMs;
    uint8_t  portMode[CFG_AD_PORTS];
    // each port's text after "A0=", inline comment removed - written into each log file so
    // YamuraView can name and scale the channel. Empty if the port isn't listed
    char     portText[CFG_AD_PORTS][CFG_AD_TEXT_LEN];
};
extern AdNodeConfig adNodeConfig[CFG_AD_NODES];

// GPS-RTK node (CAN id 0x50) - settings for its ESP32 NTRIP bridge, from [gpsrtk]:
//
//   [gpsrtk]
//   wifi1_ssid=Pit Phone          ; up to 3 networks, added to the ESP32's secrets.h ones
//   wifi1_password=...
//   caster_name=MDOT CORS         ; correction service - each line replaces secrets.h's
//   caster_host=148.149.0.87
//   caster_port=10001
//   caster_mount=NEAREST_RTCM3-GG
//   ntrip_user=...
//   ntrip_password=...
//   position=42.40, -83.37, 200   ; optional: sent to the caster while the F9P has no fix
//
// Values are taken whole (no inline comments - a ';' may be part of a password), with
// spaces trimmed from both ends. An empty section clears the hub settings on the ESP32;
// no section leaves the ESP32 alone. Sent over CAN only when the ESP32's differ, never
// while logging, never written to a log file, and never printed.
#define CFG_GPSRTK_TEXT_MAX 512        // RTK_CONFIG_TEXT_MAX in YamuraLog_Common
extern bool gpsRtkPresent;             // config.ini has a [gpsrtk] section
extern char gpsRtkText[CFG_GPSRTK_TEXT_MAX];   // "key=value\n" lines, as sent
extern uint16_t gpsRtkTextLen;

// Load /config.ini (or another path) from the SD card, overriding the defaults
// above and populating the driver list. Must be called after SD.begin().
// Returns true if the file was found and read, false if it was absent/unreadable
// (in which case the compiled defaults remain in effect).
bool LoadConfigFromSD(const char* path);

// Persist the FTP port back to config.ini, creating the file/[ftp] section if
// needed and preserving all other lines (including comments). Also updates the
// in-memory FTP_PORT. Returns true on success.
bool SaveFtpPortToConfig(const char* path, int port);
// Persist the selected driver back to config.ini, creating the file/[selected driver] section if
// needed and preserving all other lines (including comments). Also updates the
// in-memory currentDriver. Returns true on success.
bool SaveSelectedDriverToConfig(const char* path, char* driver);
#endif // CONFIG_H

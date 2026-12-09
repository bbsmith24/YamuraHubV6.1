#include "Config.h"
#include "WiFiSecrets.h"
#include <SD.h>

// Effective settings, seeded from the compiled defaults. A /config.ini on the SD
// card overrides these per-field at boot (see LoadConfigFromSD).
char SSID[CFG_STR_LEN]       = DEFAULT_SSID;
char PASSWORD[CFG_STR_LEN]   = DEFAULT_PASSWORD;
char FTP_SERVER[CFG_STR_LEN] = DEFAULT_FTP_SERVER;
char FTP_USER[CFG_STR_LEN]   = DEFAULT_FTP_USER;
char FTP_PASS[CFG_STR_LEN]   = DEFAULT_FTP_PASS;
char FTP_PATH[CFG_STR_LEN]   = DEFAULT_FTP_PATH;
int  FTP_PORT                = DEFAULT_FTP_PORT;
long UTC_OFFSET_SECONDS       = 0;
uint32_t LOG_PREALLOC_MB      = CFG_DEFAULT_PREALLOC_MB;

AdNodeConfig adNodeConfig[CFG_AD_NODES];

bool gpsRtkPresent = false;
char gpsRtkText[CFG_GPSRTK_TEXT_MAX];
uint16_t gpsRtkTextLen = 0;

// one key=value in [gpsrtk] - checked here, so a typo shows on the hub's serial port, and
// checked again by the ESP32. Values are never printed.
static void ApplyGpsRtkConfigLine(const String& key, const String& val)
{
    static const char* const keys[] =
    {
        "wifi1_ssid", "wifi1_password", "wifi2_ssid", "wifi2_password", "wifi3_ssid", "wifi3_password",
        "caster_name", "caster_host", "caster_port", "caster_mount", "ntrip_user", "ntrip_password",
        "position"
    };
    bool known = false;
    for (const char* k : keys)
    {
        known |= key == k;
    }
    if (!known)
    {
        Serial.printf("Config: [gpsrtk] unknown key '%s' - ignored\n", key.c_str());
        return;
    }
    if (val.length() == 0)
    {
        return;   // empty: the ESP32 uses its secrets.h value
    }
    if (val.indexOf('\n') >= 0)
    {
        return;
    }
    size_t need = key.length() + 1 + val.length() + 1;
    if (gpsRtkTextLen + need > CFG_GPSRTK_TEXT_MAX)
    {
        Serial.printf("Config: [gpsrtk] over %d bytes - '%s' left out\n", CFG_GPSRTK_TEXT_MAX, key.c_str());
        return;
    }
    // no terminating zero: the text is sent by its length
    memcpy(gpsRtkText + gpsRtkTextLen, key.c_str(), key.length());
    gpsRtkTextLen += key.length();
    gpsRtkText[gpsRtkTextLen++] = '=';
    memcpy(gpsRtkText + gpsRtkTextLen, val.c_str(), val.length());
    gpsRtkTextLen += val.length();
    gpsRtkText[gpsRtkTextLen++] = '\n';
}

char driverNames[CFG_MAX_DRIVERS][CFG_DRIVER_LEN];
int  driverCount = 0;
char currentDriver[CFG_DRIVER_LEN] = "Select driver";  // default if no config.ini or no [selected driver] section

static void copyVal(char* dest, size_t destLen, const String& val)
{
    strncpy(dest, val.c_str(), destLen - 1);
    dest[destLen - 1] = '\0';
}

// A2D node number from a section name "ad0" ... "ad15", or -1
static int AdSectionNode(const char* section)
{
    if (section[0] != 'a' || section[1] != 'd' || section[2] < '0' || section[2] > '9')
    {
        return -1;
    }
    int node = atoi(section + 2);
    return (node >= 0 && node < CFG_AD_NODES) ? node : -1;
}

// one key=value in an [adN] section
static void ApplyAdConfigLine(int node, const String& key, const String& val)
{
    AdNodeConfig& cfg = adNodeConfig[node];
    if (key == "rate_ms")
    {
        long rate = val.toInt();
        if (rate >= 1 && rate <= 1000)
        {
            cfg.rateMs = (uint16_t)rate;
        }
        else
        {
            Serial.printf("Config: [ad%d] rate_ms=%s out of range (1-1000), keeping %u\n", node, val.c_str(), cfg.rateMs);
        }
        return;
    }
    // A0 ... A7 - the mode is the first field
    if (key.length() == 2 && key[0] == 'a' && key[1] >= '0' && key[1] < '0' + CFG_AD_PORTS)
    {
        int port = key[1] - '0';
        // the mode is the first word - it ends at a comma, an inline ';' comment or a space
        int end = 0;
        while (end < (int)val.length() && val[end] != ',' && val[end] != ';' && val[end] != ' ' && val[end] != '\t')
        {
            end++;
        }
        String mode = val.substring(0, end);
        mode.toLowerCase();
        // the whole text, for the log file - without an inline ';' comment
        String text = val;
        int comment = text.indexOf(';');
        if (comment >= 0)
        {
            text = text.substring(0, comment);
        }
        text.trim();
        copyVal(cfg.portText[port], CFG_AD_TEXT_LEN, text);
        if (mode == "analog")       cfg.portMode[port] = CFG_AD_PORT_ANALOG;
        else if (mode == "digital") cfg.portMode[port] = CFG_AD_PORT_DIGITAL;
        else if (mode == "off")     cfg.portMode[port] = CFG_AD_PORT_OFF;
        else
        {
            cfg.portMode[port] = CFG_AD_PORT_OFF;
            Serial.printf("Config: [ad%d] A%d mode '%s' not analog/digital/off - port off\n", node, port, mode.c_str());
        }
    }
}

// Apply one trimmed, non-comment line. 'section' is the current [section] name
// (lowercased); it is updated in place when the line is a section header.
static void ApplyConfigLine(const String& line, char* section, size_t sectionLen)
{
    if (line.length() == 0 || line[0] == '#' || line[0] == ';')
    {
        return;
    }

    // Section header, e.g. [ftp]
    if (line[0] == '[' && line.endsWith("]"))
    {
        String s = line.substring(1, line.length() - 1);
        s.trim();
        s.toLowerCase();
        strncpy(section, s.c_str(), sectionLen - 1);
        section[sectionLen - 1] = '\0';
        int adNode = AdSectionNode(section);
        if (adNode >= 0)
        {
            adNodeConfig[adNode].present = true;
        }
        if (strcmp(section, "gpsrtk") == 0)
        {
            gpsRtkPresent = true;
        }
        return;
    }

    // In [drivers], each line is a bare driver name.
    if (strcmp(section, "drivers") == 0)
    {
        if (driverCount < CFG_MAX_DRIVERS)
        {
            strncpy(driverNames[driverCount], line.c_str(), CFG_DRIVER_LEN - 1);
            driverNames[driverCount][CFG_DRIVER_LEN - 1] = '\0';
            driverCount++;
        }
        else
        {
            Serial.println("Config: driver list full, ignoring extra entries");
        }
        return;
    }
 
    // Everything else is key=value.
    int eq = line.indexOf('=');
    if (eq <= 0)
    {
        return;
    }
    String key = line.substring(0, eq);
    String val = line.substring(eq + 1);
    key.trim();
    key.toLowerCase();
    val.trim();

    int adNode = AdSectionNode(section);
    if (adNode >= 0)
    {
        ApplyAdConfigLine(adNode, key, val);
    }
    else if (strcmp(section, "gpsrtk") == 0)
    {
        ApplyGpsRtkConfigLine(key, val);
    }
    else if (strcmp(section, "wifi") == 0)
    {
        if (key == "ssid")          copyVal(SSID, CFG_STR_LEN, val);
        else if (key == "password") copyVal(PASSWORD, CFG_STR_LEN, val);
    }
    else if (strcmp(section, "ftp") == 0)
    {
        if (key == "server")        copyVal(FTP_SERVER, CFG_STR_LEN, val);
        else if (key == "user")     copyVal(FTP_USER, CFG_STR_LEN, val);
        else if (key == "pass")     copyVal(FTP_PASS, CFG_STR_LEN, val);
        else if (key == "path")     copyVal(FTP_PATH, CFG_STR_LEN, val);
        else if (key == "port")
        {
            int p = val.toInt();
            if (p > 0 && p <= 65535)
            {
                FTP_PORT = p;
            }
        }
    }
    else if (strcmp(section, "time") == 0)
    {
        // utc_offset is in hours (may be fractional, e.g. 5.5); store as seconds
        if (key == "utc_offset") UTC_OFFSET_SECONDS = (long)(val.toFloat() * 3600.0);
    }
    else if (strcmp(section, "logging") == 0)
    {
        if (key == "prealloc_mb")
        {
            long mb = val.toInt();
            if (mb < 0) mb = 0;
            if (mb > CFG_MAX_PREALLOC_MB) mb = CFG_MAX_PREALLOC_MB;
            LOG_PREALLOC_MB = (uint32_t)mb;
        }
    }
    // In [selected driver], next line is index of current driver name
    else if (strcmp(section, "selected driver") == 0)
    {
        if (key == "driver")
        {
            strncpy(currentDriver, val.c_str(), CFG_DRIVER_LEN - 1);
            #ifdef DEBUG_VERBOSE
            Serial.print("Config: selected driver ");
            Serial.println(currentDriver);
            #endif
        }
    }
}

bool LoadConfigFromSD(const char* path)
{
    driverCount = 0;
    // A2D nodes: no section = leave the node alone; a section starts with every port off
    for (int node = 0; node < CFG_AD_NODES; node++)
    {
        adNodeConfig[node].present = false;
        adNodeConfig[node].rateMs = CFG_AD_DEFAULT_RATE_MS;
        memset(adNodeConfig[node].portMode, CFG_AD_PORT_OFF, CFG_AD_PORTS);
        memset(adNodeConfig[node].portText, 0, sizeof(adNodeConfig[node].portText));
    }
    gpsRtkPresent = false;
    gpsRtkTextLen = 0;

    if (!path || !SD.exists(path))
    {
        Serial.print("Config: no ");
        Serial.print(path ? path : "(null)");
        Serial.println(" - using compiled defaults");
        return false;
    }

    File f = SD.open(path, FILE_READ);
    if (!f)
    {
        Serial.print("Config: could not open ");
        Serial.println(path);
        return false;
    }

    char section[16] = "";
    String line;
    bool eof = false;
    while (!eof)
    {
        int c = f.read();
        if (c < 0)
        {
            eof = true;   // process the final (possibly newline-less) line, then stop
        }
        if (c == '\n' || eof)
        {
            line.trim();
            ApplyConfigLine(line, section, sizeof(section));
            line = "";
        }
        else if (c != '\r')
        {
            line += (char)c;
        }
    }
    f.close();

    Serial.print("Config: loaded ");
    Serial.print(path);
    Serial.print(" (SSID=");
    Serial.print(SSID);
    Serial.print(", FTP=");
    Serial.print(FTP_SERVER);
    Serial.print(":");
    Serial.print(FTP_PORT);
    Serial.print(", ");
    Serial.print(driverCount);
    Serial.print(" driver(s), log prealloc ");
    Serial.print(LOG_PREALLOC_MB);
    Serial.println(" MB)");
    Serial.print("current driver ");
    Serial.println(currentDriver);
    if (gpsRtkPresent)
    {
        Serial.printf("Config: [gpsrtk] %u bytes for the GPS-RTK node (values not shown)\n", gpsRtkTextLen);
    }
    return true;
}

// Read config.ini into lines[], replace (or insert) section/key = value while
// preserving every other line, and write it back. Comment/blank lines are kept.
static bool SetConfigValue(const char* path, const char* wantSection, const char* wantKey, const char* value)
{
    static const int MAX_LINES = 128;
    String lines[MAX_LINES];
    int nLines = 0;
    bool truncatedRead = false;

    if (path && SD.exists(path))
    {
        File f = SD.open(path, FILE_READ);
        if (f)
        {
            String cur;
            bool eof = false;
            while (!eof)
            {
                int c = f.read();
                if (c < 0) eof = true;
                if (c == '\n' || eof)
                {
                    // drop the empty fragment after a trailing newline at EOF
                    if (!(eof && cur.length() == 0))
                    {
                        if (nLines < MAX_LINES) lines[nLines++] = cur;
                        else truncatedRead = true;
                    }
                    cur = "";
                }
                else if (c != '\r')
                {
                    cur += (char)c;
                }
            }
            f.close();
        }
    }

    // Refuse to rewrite a file we could not fully read - avoids truncating it.
    if (truncatedRead)
    {
        Serial.println("Config: file too large to update safely, not saved");
        return false;
    }

    String wantSec = String(wantSection); wantSec.toLowerCase();
    String wantK = String(wantKey); wantK.toLowerCase();

    // Find the target section span [secStart, secEnd).
    int secStart = -1;
    int secEnd = nLines;
    for (int i = 0; i < nLines; i++)
    {
        String t = lines[i]; t.trim();
        if (t.length() >= 2 && t[0] == '[' && t.endsWith("]"))
        {
            String s = t.substring(1, t.length() - 1); s.trim(); s.toLowerCase();
            if (secStart < 0 && s == wantSec)
            {
                secStart = i;
            }
            else if (secStart >= 0)
            {
                secEnd = i;
                break;
            }
        }
    }

    String newLine = String(wantKey) + "=" + value;

    if (secStart < 0)
    {
        // section absent: append "[section]" then the key
        if (nLines < MAX_LINES) lines[nLines++] = String("[") + wantSection + "]";
        if (nLines < MAX_LINES) lines[nLines++] = newLine;
    }
    else
    {
        int keyLine = -1;
        for (int i = secStart + 1; i < secEnd; i++)
        {
            String t = lines[i]; t.trim();
            if (t.length() == 0 || t[0] == '#' || t[0] == ';') continue;
            int eq = t.indexOf('=');
            if (eq > 0)
            {
                String k = t.substring(0, eq); k.trim(); k.toLowerCase();
                if (k == wantK) { keyLine = i; break; }
            }
        }
        if (keyLine >= 0)
        {
            lines[keyLine] = newLine;  // replace in place
        }
        else if (nLines < MAX_LINES)
        {
            // insert right after the section header
            for (int i = nLines; i > secStart + 1; i--) lines[i] = lines[i - 1];
            lines[secStart + 1] = newLine;
            nLines++;
        }
    }

    if (SD.exists(path)) SD.remove(path);
    File f = SD.open(path, FILE_WRITE);
    if (!f)
    {
        Serial.print("Config: could not write ");
        Serial.println(path);
        return false;
    }
    for (int i = 0; i < nLines; i++)
    {
        f.print(lines[i]);
        f.print("\n");
    }
    f.close();

    Serial.print("Config: saved ");
    Serial.print(wantSection); Serial.print("/"); Serial.print(wantKey);
    Serial.print(" = "); Serial.println(value);
    return true;
}

bool SaveFtpPortToConfig(const char* path, int port)
{
    FTP_PORT = port;
    char portStr[8];
    snprintf(portStr, sizeof(portStr), "%d", port);
    return SetConfigValue(path, "ftp", "port", portStr);
}
bool SaveSelectedDriverToConfig(const char* path, char* driver)
{
    strcpy(currentDriver, driver);
    return SetConfigValue(path, "selected driver", "driver", driver);
}


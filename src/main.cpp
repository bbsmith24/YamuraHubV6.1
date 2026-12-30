//
// YamuraLog Hub
// Teensy 4.1/CAN FD
// Brian B. Smith
// Yamura Motors LLC
// brianbsmith.com
// February 2022
//
// 05/2026 
// replaced open source FTP client with custom implementation to 
// support large file transfers and directory listing. Also eliminated
// versioning issues with Arduino libraries by implementing FTP client 
// functionality directly in the main codebase. Uses ESP FTP display board
// with built in microSD card slot for WiFi and file storage
// 
// Requires FlexCAN_T4 for Teensy 4.0/4.1 CAN 
// can1 and can2 are CAN2.0B
// can3 is CAN FD
//
//  MIT License
//  Copyright (c) 2022 Brian B Smith - info@brianbsmith.com
//
//  Permission is hereby granted, free of charge, to any person obtaining a copy
//  of this software and associated documentation files (the "Software"), to deal
//  in the Software without restriction, including without limitation the rights
//  to use, copy, modify, merge, publish, distribute, sublicense, and / or sell
//  copies of the Software, and to permit persons to whom the Software is
//  furnished to do so, subject to the following conditions:
//
//  The above copyright notice and this permission notice shall be included in all
//  copies or substantial portions of the Software.
//
//  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
//  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
//  SOFTWARE.
// 

#include "main.h"        // Contains pin definitions
#include "Config.h"      // Effective WiFi/FTP settings + driver list (config.ini)
#include "LogWriter.h"   // Buffered, pre-allocated log file writer

// Global FTP client instance
FTPClient ftpClient;
/// TFT display
TFT_eSPI tftDisplay = TFT_eSPI();
// int screenSize[4];
// int8_t fontHeight = 12;
// int fontWidth;
// int textPosition[2] = { 5, 12 };
// int screenRotation = 1;

// menu instance
TFTMenu tftMenu;

// 1024-frame receive queue: the interrupt keeps filling it while the logging loop waits on the card
FlexCAN_T4FD<CAN3, RX_SIZE_1024, TX_SIZE_16> canFD;  // can3 port
// using 11 bit Identifiers
//          1
// 01234567890
// -------      7 bit node type   (0x00 to 0x3F)
//        ----  4 bit node number (0x00 to 0x0F)
// hub gets lowest possible number so it has bus priority
// YamuraLog device IDs (all use standard 11 bit IDs)
// HUB       0000001 0000      (only one allowed) 0x10  (this node)
// (0x20 was the Control box - obsolete, removed; logging is started/stopped by the hub buttons)
// A2D       0000011 0000-1111                    0x30-0x3F
// Accel     0000100 0000      (only one allowed) 0x40
// GPS       0000101 0000      (only one allowed) 0x50
// Tire      0000110 0000-1111                    0x60-0x6F
// Shock     0000111 0000-1111                    0x70-0x7F
// WheelSpd  0001000 0000-1111                    0x80-0x8F
// RPM       0001001 0000      (only one allowed) 0x90
// CAN       0001010 0000      (only one allowed) 0xA0
#define CANID 0x010
bool timeValid = false;
///
///
///
void setup() 
{
    Serial.begin(115200);
    // Initialize menu buttons
    tftMenu.bannerString = "Yamura Motors LLC Data Logger";
    tftMenu.buttons[0].buttonPin = BUTTON_0;
    tftMenu.buttons[0].buttonName = "SELECT";
    tftMenu.buttons[1].buttonPin = BUTTON_1;        
    tftMenu.buttons[1].buttonName = "UP";
    tftMenu.buttons[2].buttonPin = BUTTON_2;
    tftMenu.buttons[2].buttonName = "DOWN";
    for (int btnIdx = 0; btnIdx < TFTMenu::buttonCount; btnIdx++)
    {

        tftMenu.buttons[btnIdx].buttonState = HIGH;
        tftMenu.buttons[btnIdx].lastButtonState = HIGH;
        tftMenu.buttons[btnIdx].lastDebounceTime = millis();
        tftMenu.buttons[btnIdx].buttonChanged = false;
        pinMode(tftMenu.buttons[btnIdx].buttonPin, INPUT_PULLUP);
    }
    // Set TFT display pointer in menu instance
    tftMenu.tftDisplay = &tftDisplay;
    // draw live upload progress on the TFT during sends
    ftpClient.progressCallback = UploadProgressTFT;
    /// Define main menu choices
    sprintf(outStr, "Send Last File (%s)", sendLogFileName);
    TFTMenu::MenuChoice mainMenuChoices[6];
    sprintf(outStr, "Start Logging (%s)", currentDriver);
    mainMenuChoices[0].description = outStr;
    mainMenuChoices[0].result = START_LOGGING;
    sprintf(outStr, "Send Last File (%s)", sendLogFileName);
    mainMenuChoices[1].description = outStr;
    mainMenuChoices[1].result = SEND_LAST_FILE;
    mainMenuChoices[2].description = currentDriver + String(" (current selected)");  // selected driver name from config.ini
    mainMenuChoices[2].result = SELECT_DRIVER;
    mainMenuChoices[3].description = "Send File";
    mainMenuChoices[3].result = SEND_FILE;
    mainMenuChoices[4].description = "Get File";
    mainMenuChoices[4].result = GET_FILE;
    mainMenuChoices[5].description = "Settings";
    mainMenuChoices[5].result = CHANGE_SETTINGS;

    // Wait for Serial connection
    unsigned long startTime = millis();
    while (!Serial && millis() - startTime < 5000) {
        delay(10);
    }
    // If the last reset was a crash (fault, watchdog), Teensy keeps the details
    // across the reboot - print them. Nothing prints after a power dip.
    if (CrashReport)
    {
        Serial.print(CrashReport);
    }
    else
    {
        Serial.println("Startup: no crash report (power-on, program or power-dip reset)");
    }
    #ifdef DEBUG_VERBOSE
    Serial.println("\n=====================================================");
    Serial.println(  "* Teensy FTP Client with AirLift WiFi - C++ Version *");
    Serial.println(  "=====================================================\n");
    #endif
    // Configure WiFi control pins
    // CS high (not selected)
    pinMode(SPIWIFI_SS, OUTPUT);
    digitalWrite(SPIWIFI_SS, HIGH);
    // Reset pin high (normal operation)
    pinMode(ESP32_RESETN, OUTPUT);
    digitalWrite(ESP32_RESETN, HIGH);
    // Interrupt pin as input
    pinMode(SPIWIFI_ACK, INPUT);  
    #ifdef DEBUG_VERBOSE
    Serial.println();
    Serial.println("SPI Pins");
    Serial.println("========");
    Serial.print("SPI SDO(MOSI) pin: ");
    Serial.println(WIFI_SPI_MOSI_PIN);
    Serial.print("SPI SDI(MISO) pin: ");
    Serial.println(WIFI_SPI_MISO_PIN);
    Serial.print("SPI SCK pin:       ");
    Serial.println(WIFI_SPI_SCK_PIN);

    Serial.println();
    Serial.println("Airlift pins");
    Serial.println("============");
    Serial.print("CS pin:    ");
    Serial.println(SPIWIFI_SS);
    Serial.print("RST pin:   ");
    Serial.println(ESP32_RESETN);
    Serial.print("IRQ pin:   ");
    Serial.println(SPIWIFI_ACK);
    Serial.print("GPIO0 pin: ");
    Serial.println(ESP32_GPIO0);    

    Serial.println();
    Serial.println("TFT pins");
    Serial.println("========");
    Serial.print("TFT_CS pin: ");
    Serial.println(TFT_CS);    
    Serial.print("TFT_DC pin: ");
    Serial.println(TFT_DC);    
    Serial.print("TFT_RST pin: ");
    Serial.println(TFT_RST);    

    Serial.println();
    Serial.println("SD card");
    Serial.println("=======");
    Serial.println("Teensy 4.1 built-in microSD slot (SDIO)");
    Serial.println();

    Serial.println();
    Serial.println("LED indicator pins");
    Serial.println("=======");
    Serial.print("RECORDING LED pin: ");
    Serial.println(RECORDING_LED);
    Serial.print("GPS STATUS LED pin: ");
    Serial.println(GPS_STATUS_LED);
    Serial.println();
    #endif
    // Initialize indicator LEDs
    pinMode(RECORDING_LED, OUTPUT); 
    pinMode(GPS_STATUS_LED, OUTPUT);

    #ifdef DEBUG_VERBOSE
    Serial.println("Blinking indicator LEDs to show system is starting up...");
    for(int idx = 0; idx < 10; idx++)
    {
        digitalWrite(RECORDING_LED, LOW);
        digitalWrite(GPS_STATUS_LED, HIGH);
        delay(100);
        digitalWrite(RECORDING_LED, HIGH);
        digitalWrite(GPS_STATUS_LED, LOW);
        delay(100);
    }
    #endif
    digitalWrite(RECORDING_LED, LOW);
    digitalWrite(GPS_STATUS_LED, LOW);

    // Initialize SPI for WiFi module
    #ifdef DEBUG_VERBOSE
    Serial.println("Initializing SPI for WiFi module...");
    #endif
    // WiFiNINA requires SPI mode 0, MSB first, and specific clock speed
    // Teensy 4.1 runs at 600MHz, so SPI clock divisor must be much higher
    // WiFiNINA specs: max 8MHz SPI clock, but slower is more reliable
    //SPI_CLOCK_DIV128 = 600MHz / 128 = 4.6875MHz (very conservative)
    SPI.begin();
    SPI.setClockDivider(SPI_CLOCK_DIV128);  // 600MHz / 128 = 4.6875MHz (very conservative for AirLift)
    SPI.setDataMode(SPI_MODE0);
    SPI.setBitOrder(MSBFIRST);

    // Try to set WiFi pins for the AirLift module
    WiFi.setPins(SPIWIFI_SS, SPIWIFI_ACK, ESP32_RESETN, ESP32_GPIO0);

    // Initialize WiFi module
    // Note: WiFi.setPins() is not available in Teensy's WiFiNINA library
    // PIN configuration is already handled above through pinMode() and digitalWrite()
    #ifdef DEBUG_VERBOSE
    Serial.println("WiFi module pins configured, waiting for module to initialize...");
    #endif
    delay(500);  // Give WiFi module time to initialize
 
    // Check if WiFi module is present
    int wifiStatus = WiFi.status();
    #ifdef DEBUG_VERBOSE
    Serial.print("WiFi module status: ");
    Serial.println(wifiStatus);
    #endif
    if (wifiStatus == WL_NO_SHIELD || 
        wifiStatus == WL_NO_MODULE) 
    {
        #ifdef DEBUG_VERBOSE
        Serial.println("FAILED");
        if(wifiStatus == WL_NO_SHIELD) 
        {
            Serial.println("ERROR: No WiFi shield found!");
        }
        else 
        {
            Serial.println("ERROR: No WiFi module found!");
        }
        // Try to reset the WiFi module
        Serial.println("Attempting to reset WiFi module...");
        #endif
        digitalWrite(ESP32_RESETN, LOW);
        delay(100);
        digitalWrite(ESP32_RESETN, HIGH);
        delay(1000);
        
        wifiStatus = WiFi.status();

        #ifdef DEBUG_VERBOSE
        Serial.print("WiFi module status after reset: ");
        Serial.println(wifiStatus);
        #endif

        if (wifiStatus == WL_NO_SHIELD || wifiStatus == WL_NO_MODULE) {
            while (true) 
            {
                delay(1000);
            }
        }
    }

    #ifdef DEBUG_VERBOSE
    Serial.println("OK - WiFi module detected");
    #endif
    String fv = WiFi.firmwareVersion();
    // check for the WiFi module:
    #ifdef DEBUG_VERBOSE
    sprintf(outStr, "Airlift OK - firmware version %s", fv.c_str());
    Serial.println(outStr);
    if (fv < "1.0.0")
    {
      Serial.println("Please upgrade the Airlift firmware");
    }
    else
    {
      Serial.println("Airlift firmware version is up to date");
    }
    Serial.println("==================================");
    #endif
    
    // Initialize SD card
    #ifdef DEBUG_VERBOSE
    Serial.print("Initializing SD card...");
    #endif
    // No card is not fatal: the hub runs without one and SDCardCheck() mounts a
    // card when it is inserted (this first begin() also sets up card detection).
    sdReady = SD.begin(BUILTIN_SDCARD);
    // Register the callback sd file date/time callback function
    SdFile::dateTimeCallback(DateTimeProvider);
    if (sdReady)
    {
        #ifdef DEBUG_VERBOSE
        Serial.println("SD card initialized successfully");
        root = SD.open("/");
        ListFiles(root);
        root.close();
        #endif
        // Load /config.ini if present - overrides the WiFi/FTP defaults from
        // WiFiSecrets.h and populates the driver list.
        LoadConfigFromSD("/config.ini");
    }
    else
    {
        Serial.println("No SD card - insert one to log (using compiled defaults until then)");
    }
    ftpClient.ftpListenerPort = FTP_PORT;  // config default; Settings menu can still change it
    // Initialize TFT display
    tftMenu.TFTInitialization();

    // CAN-FD setup
    canFD.begin();
    CANFD_timings_t canfdConfig;
    canfdConfig.clock = CLK_24MHz;
    canfdConfig.baudrate = ARB_BAUD;
    canfdConfig.baudrateFD = FD_BAUD;
    canfdConfig.propdelay = 190;
    canfdConfig.bus_length = 1;
    canfdConfig.sample = 75;
    canFD.setRegions(64);
    canFD.setBaudRateAdvanced(canfdConfig, 1, 1);
    // receive MBs start at 0
    canFD.setMB(MB0, RX, STD);  // unused (was the obsolete control box, 0x20)
    canFD.setMB(MB1, RX, STD);  // A2D node(s)
    canFD.setMB(MB2, RX, STD);  // IMU node
    canFD.setMB(MB3, RX, STD);  // GPS node
    canFD.setMB(MB4, RX, STD);  // IR tire tenp node(s)
    canFD.setMB(MB5, RX, STD);  // shock position node(s) fast A2D
    canFD.setMB(MB6, RX, STD);  // wheel speed counter node(s)
    canFD.setMB(MB7, RX, STD);
    canFD.setMB(MB8, RX, STD);
    canFD.setMB(MB9, RX, STD);  // Bluetooth node (OBD-II, TPMS)
    canFD.setMB(MB10, RX, STD); // node hellos (configuration)
    //canFD.setMB(MB11,RX,STD);
    // transmit mailboxes - needed?
    //canFD.setMB(MB9,TX,STD);
    //canFD.setMB(MB13,TX,STD);
    //canFD.setMBFilter(REJECT_ALL);
    canFD.enableMBInterrupts();

    // mailbox 0 - unused, reject everything
    canFD.setMBFilter(MB0, REJECT_ALL);

    // mailbox 1 - messages from A2D nodes
    canFD.setMBFilterRange(MB1, 0x30, 0x3F);
    canFD.enhanceFilter(MB1);
    canFD.onReceive(MB1, CAN_A2DMessage);

    // mailbox 2 - messages from accelerometer node
    canFD.setMBFilterRange(MB2, 0x40, 0x4F);
    canFD.enhanceFilter(MB2);
    canFD.onReceive(MB2, CAN_AccelMessage);

    // mailbox 3 - messages from gps node
    canFD.setMBFilterRange(MB3, 0x50, 0x5F);
    canFD.enhanceFilter(MB3);
    canFD.onReceive(MB3, CAN_GPSMessage);

    // mailbox 4 - messages from IR tire temp nodes
    canFD.setMBFilterRange(MB4, 0x60, 0x6F);
    canFD.enhanceFilter(MB4);
    canFD.onReceive(MB4, CAN_TireIRMessage);

    // mailbox 5 - messages from shock position nodes
    canFD.setMBFilterRange(MB5, 0x70, 0x7F);
    canFD.enhanceFilter(MB5);
    canFD.onReceive(MB5, CAN_ShockMessage);

    // mailbox 6 - messages from wheel speed nodes
    canFD.setMBFilterRange(MB6, 0x80, 0x8F);
    canFD.enhanceFilter(MB6);
    canFD.onReceive(MB6, CAN_WheelSpeedMessage);

    // mailbox 7 - messages from the RPM node
    canFD.setMBFilterRange(MB7, 0x90, 0x9F);
    canFD.enhanceFilter(MB7);
    canFD.onReceive(MB7, CAN_RPMMessage);

    // mailbox 8 - messages from the hardwired OBD-II node (0xA0 reading, 0xA1 status)
    canFD.setMBFilterRange(MB8, 0xA0, 0xAF);
    canFD.enhanceFilter(MB8);
    canFD.onReceive(MB8, CAN_CANMessage);

    // mailbox 9 - messages from the Bluetooth node (0xB0 OBD, 0xB1 TPMS, 0xB2 status)
    canFD.setMBFilterRange(MB9, 0xB0, 0xBF);
    canFD.enhanceFilter(MB9);
    canFD.onReceive(MB9, CAN_BTMessage);

    // mailbox 10 - node hellos (0x700 + node id), answered with the node's configuration from config.ini
    canFD.setMBFilterRange(MB10, NODE_HELLO_BASE, NODE_HELLO_BASE + 0xFF);
    canFD.enhanceFilter(MB10);
    canFD.onReceive(MB10, CAN_NodeHello);

    #ifdef DEBUG_VERBOSE
    sprintf(outStr, "CAN bus ready");
    #endif
    tftMenu.DrawString(outStr, tftMenu.textPosition[0], tftMenu.textPosition[1], GFXFF);
    delay(1000);

    // CAN send timer
    #ifdef DEBUG_VERBOSE
    Serial.println("Start timer in setup");
    sprintf(outStr, "Start Heartbeat timer");
    //tftDisplay.drawString(outStr, tftMenu.textPosition[0], tftMenu.textPosition[1], GFXFF);
    //tftMenu.textPosition[1] += tftMenu.fontHeight;
    //
    #endif
    delay(1000);
    bool timerOK = timer.begin(SendHeartbeat, TIMER_1HZ);  // Send heartbeat frame every 1000ms in setup
    if (!timerOK)
    {
        #ifdef DEBUG_VERBOSE
        Serial.println("Error starting SendHeartbeat timer");
        #endif
        sprintf(outStr, "Error starting Heartbeat timer");
        tftMenu.DrawString(outStr, tftMenu.textPosition[0], tftMenu.textPosition[1], GFXFF);
        delay(1000);
    }
    #ifdef DEBUG_VERBOSE
    else
    {
        Serial.println("Heartbeat timer started");
    }
    #endif
    sprintf(outStr, "Heartbeat timer started");
     tftMenu.textPosition[1] += tftMenu.fontHeight;
    tftMenu.DrawString(outStr, tftMenu.textPosition[0], tftMenu.textPosition[1], GFXFF);
    canFD.mailboxStatus();

    sprintf(sendLogFileName, "-");
}
///
///
///
void loop() 
{
  #ifdef DEBUG_EXTRA_VERBOSE
  Serial.print("loop() current deviceState: ");
  Serial.println(deviceState);
  #endif
  sprintf(outStr, "Send Last File (%s)", sendLogFileName);
  switch (deviceState)
  {
    case DISPLAY_MENU:
      MainMenu();
      break;
    case SELECT_DRIVER:
      if (RequireSDCard())  // the choice is saved to config.ini
      {
        SelectDriverMenu();
      }
      deviceState = DISPLAY_MENU;
      break;
    case START_LOGGING:
      StartLogging();
      deviceState = DISPLAY_MENU;
      break;
    case SEND_LAST_FILE:
      SendFile(sendLogFileName);
      deviceState = DISPLAY_MENU;
      break;
    case SEND_FILE:
      SendFileMenu();
      deviceState = DISPLAY_MENU;
      break;
    case GET_FILE:
      GetFileMenu();
      deviceState = DISPLAY_MENU;
      break;
    case CHANGE_SETTINGS:
      ChangeSettingsMenu();
      break;
    case DELETE_LOG_FILES:
      if (RequireSDCard())
      {
        Serial.println("DeleteLogFiles() - deleting log files");
        root = SD.open("/");
        DeleteLogFiles(root);
        sendLogFileName[0] = '-';  // reset to no file
      }
      deviceState = DISPLAY_MENU;
      break;
    case DELETE_ALL_FILES:
      if (RequireSDCard())
      {
        Serial.println("DeleteAllFiles() - deleting all files");
        root = SD.open("/");
        DeleteAllFiles(root);
        sendLogFileName[0] = '-';  // reset to no file
      }
      deviceState = DISPLAY_MENU;
      break;
    case LIST_FILES:
      if (RequireSDCard())
      {
        ListFilesMenu();  // shows files on the TFT; returns to the settings menu
      }
      else
      {
        deviceState = CHANGE_SETTINGS;
      }
      break;
    case SELECT_FTP_PORT:
      Serial.println("SelectFtpPort() - selecting FTP port");
      SelectFtpPort();
      deviceState = DISPLAY_MENU;
      break;
    case SELECT_DEBUG:
      SelectDebugDisplay();
      deviceState = DISPLAY_MENU;
      break;
    default:
      break;
  }
}
//
//
//
void MainMenu()
{
    #ifdef DEBUG_EXTRA_VERBOSE
    Serial.println("MainMenu() - displaying main menu");
    #endif
    int menuCount = 5;
    TFTMenu::MenuChoice mainMenuChoices[6];
    if (sdReady)
    {
        sprintf(outStr, "Start Logging (%s)", currentDriver);
    }
    else
    {
        sprintf(outStr, "NO SD CARD - insert card");
    }
    mainMenuChoices[0].description = outStr;
    mainMenuChoices[0].result = START_LOGGING;
    //
    sprintf(outStr, "Send Last File (%s)", sendLogFileName);
    mainMenuChoices[1].description = outStr;
    mainMenuChoices[1].result = SEND_LAST_FILE;
    //
    //mainMenuChoices[2].description = currentDriver + String(" (current selected)");  // selected driver name from config.ini
    //mainMenuChoices[2].result = SELECT_DRIVER;
    //
    mainMenuChoices[2].description = "Send File";
    mainMenuChoices[2].result = SEND_FILE;
    //
    mainMenuChoices[3].description = "Get File";
    mainMenuChoices[3].result = GET_FILE;
    //
    mainMenuChoices[4].description = "Settings";
    mainMenuChoices[4].result = CHANGE_SETTINGS;
    // redraw the menu when a card is removed or inserted while it is showing
    tftMenu.idleCheck = SDCardCheckIdle;
    tftMenu.idleResult = DISPLAY_MENU;
    deviceState = tftMenu.MenuSelect(12, mainMenuChoices, menuCount, START_LOGGING);
    tftMenu.idleCheck = nullptr;
}
//
//
//
void SelectDriverMenu()
{
    #ifdef DEBUG_VERBOSE
    Serial.println("SelectDriverMenu() - displaying select driver menu");
    #endif

    if (driverCount <= 0)
    {
        tftMenu.NotImplementedScreen("No drivers in config.ini");
        deviceState = DISPLAY_MENU;
        return;
    }

    // build a selectable menu from the driver list (same pattern as SelectLocalFile)
    TFTMenu::MenuChoice *driverMenu = (TFTMenu::MenuChoice*)calloc(driverCount, sizeof(TFTMenu::MenuChoice));
    if (!driverMenu)
    {
        tftMenu.NotImplementedScreen("Out of memory building list");
        deviceState = DISPLAY_MENU;
        return;
    }
    for (int i = 0; i < driverCount; i++)
    {
        driverMenu[i].description = driverNames[i];
        driverMenu[i].result = i;
    }

    int selectedIdx = tftMenu.MenuSelect(12, driverMenu, driverCount, 0);
    strncpy(currentDriver, driverMenu[selectedIdx].description.c_str(), CFG_DRIVER_LEN - 1);
    currentDriver[CFG_DRIVER_LEN - 1] = '\0';
    free(driverMenu);

    #ifdef DEBUG_VERBOSE
    Serial.print("Selected driver: ");
    Serial.println(currentDriver);
    #endif
    SaveSelectedDriverToConfig("/config.ini", currentDriver);
    deviceState = DISPLAY_MENU;
}
//
// Filesystem-safe log filename prefix built from the selected driver name:
// keeps only letters/digits/'-'/'_' (dropping spaces, dots and anything else the
// menu parser or FAT dislikes) and caps the length so the full
// "/<prefix>NNN.yl5" name fits sendLogFileName / the SD library. Falls back to
// "sdLog" when no driver is chosen or the name has no usable characters.
//
const char* LogFilePrefix()
{
    // Leave room for '/', up to a 5-digit index, ".yl5" and the null terminator.
    static const size_t maxPrefix = sizeof(sendLogFileName) - 1 - 5 - 4 - 1;
    static char prefix[sizeof(sendLogFileName)];
    size_t n = 0;
    for (const char* p = currentDriver; *p != '\0' && n < maxPrefix; p++)
    {
        char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_')
        {
            prefix[n++] = c;
        }
    }
    prefix[n] = '\0';
    if (n == 0)
    {
        strcpy(prefix, "sdLog");
    }
    return prefix;
}
//
//
//
void StartLogging()
{
    if (!RequireSDCard())
    {
        return;
    }
    #ifdef DEBUG_VERBOSE
    Serial.println("Stop heartbeat to start logging");
    #endif
    timer.end();  // stop heartbeat before logging starts
    int fileIdx = GetNextLogFileIdx();
    sprintf(sendLogFileName, "/%s%03d.yl5", LogFilePrefix(), fileIdx);
    #ifdef DEBUG_VERBOSE
    Serial.printf("Opening log file %s for writing\n", sendLogFileName);
    #endif

    digitalWrite(RECORDING_LED, HIGH);  // turn on recording LED

    tftDisplay.fillScreen((uint16_t)~TFT_GREEN);
    tftDisplay.setRotation(1);
    tftMenu.DisplayBanner();
    tftDisplay.setFreeFont(FSS12);
    int16_t fontHeight = tftDisplay.fontHeight(GFXFF);
    int16_t textPosition[2];
    textPosition[0] = tftMenu.textPosition[0];
    textPosition[1] = tftMenu.fontHeight * 2;
    tftDisplay.setTextColor((uint16_t)~TFT_BLACK, (uint16_t)~TFT_GREEN);
    sprintf(outStr, "START LOGGING at %lu", millis());
    tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
    textPosition[1] += fontHeight;
    sprintf(outStr, "%s", sendLogFileName);
    tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
    textPosition[1] += fontHeight;
    //
    // Reserve LOG_PREALLOC_MB of contiguous space up front ([logging] prealloc_mb
    // in config.ini) so the card doesn't allocate clusters mid-run.
    bool preallocated = false;
    uint64_t preallocBytes = (uint64_t)LOG_PREALLOC_MB * 1024ULL * 1024ULL;
    if (!LogOpen(sendLogFileName, preallocBytes, &preallocated))
    {
        #ifdef DEBUG_VERBOSE
        Serial.printf("Failed to open file %s for writing\n", sendLogFileName);
        #endif
        sprintf(outStr, "Logging Failed %s", sendLogFileName);
        tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
        textPosition[1] += fontHeight;
        logData = false;
        digitalWrite(RECORDING_LED, LOW);           // not recording after all
        timer.begin(SendHeartbeat, TIMER_1HZ);      // stopped above - restart it, as the normal exit does
        return;
    }
    // channel names and scaling from config.ini, ahead of any data
    WriteChannelMetadata();
    if (preallocBytes == 0)
    {
        sprintf(outStr, "No pre-allocation");
    }
    else if (preallocated)
    {
        sprintf(outStr, "Pre-allocated %lu MB", (unsigned long)LOG_PREALLOC_MB);
    }
    else
    {
        sprintf(outStr, "Pre-alloc %lu MB FAILED", (unsigned long)LOG_PREALLOC_MB);
    }
    tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
    textPosition[1] += fontHeight;
    #ifdef DEBUG_VERBOSE
    Serial.printf("Start logging to %s at %dms (%s)\n", sendLogFileName, millis(), outStr);
    #endif
    logData = true;
    while (true)
    {
        canFD.events();
        currentMillis = millis();
        LogService(currentMillis);   // periodic flush of buffered data to the card
        // card pulled mid-run: stop at once rather than keep writing into nothing
        if (SDCardCheck() && !sdReady)
        {
            SDCardLostDuringLogging();
            break;
        }
        tftMenu.CheckButton(currentMillis, 0);
        if (tftMenu.buttons[0].buttonReleased)
        {
            StopLogging();
            tftMenu.buttons[0].buttonReleased = false;
            break;
        }
    }
    deviceState = DISPLAY_MENU;

    #ifdef DEBUG_VERBOSE
    Serial.println("Restart heartbeat after logging");
    #endif
    timer.begin(SendHeartbeat, TIMER_1HZ);  // restart heartbeat after logging ends
}
//
//
// upload progress callback (registered on ftpClient) - draws the live progress
// line in place at progressY. fillRect clears the line first so it overwrites
// cleanly (proportional fonts don't paint a background over old text).
//
void UploadProgressTFT(size_t sent, size_t total)
{
    int pct = total ? (int)((sent * 100) / total) : 0;
    sprintf(outStr, "%d%%  %u / %u", pct, (unsigned)sent, (unsigned)total);
    tftDisplay.fillRect(0, progressY, tftDisplay.width(), tftMenu.fontHeight + 2, TFT_WHITE);
    tftDisplay.drawString(outStr, 0, progressY, GFXFF);
}
//
//
void SendFileMenu()
{
    if (!RequireSDCard())
    {
        return;
    }
    char fileNameToSend[64];
    // get the file name to send from the user through the TFT menu
    SelectLocalFile(fileNameToSend);
    SendFile(fileNameToSend);
}
//
//
//
void SendFile(char* fileNameToSend)
{
    char fileNameToSendSize[64];
    String fileNameStrToSend = sendLogFileName;
    int spaceIdx = fileNameStrToSend.indexOf(".");
    if(!strcmp(fileNameToSend, "-"))
    {
      sprintf(outStr, "No recent file - record first");
      tftMenu.NotImplementedScreen(outStr);
      deviceState = DISPLAY_MENU;
      return;
    }
    if (!RequireSDCard())
    {
      deviceState = DISPLAY_MENU;
      return;
    }

    // stop heartbeat before file upload to FTP server
    #ifdef DEBUG_VERBOSE
    Serial.println("Stop heartbeat timer to send file to FTP server");
    #endif
    timer.end();  

    // clean up the file name - split on space between name and size
    if(spaceIdx > -1)
    {
      spaceIdx = fileNameStrToSend.indexOf(" ", spaceIdx);
      strcpy(fileNameToSend, fileNameStrToSend.substring(0, spaceIdx).c_str());
      strcpy(fileNameToSendSize, fileNameStrToSend.substring(spaceIdx).c_str());
    }
    bool sendResult = false;
    int attemptCount = 0;
    // Keep WiFi associated across retries within this send - re-associating per
    // attempt is the slow part; a data-connection drop just needs a fresh try.
    ftpClient.keepWiFiAlive = true;
    while(!sendResult)
    {
      #ifdef DEBUG_VERBOSE
      sprintf(outStr, "%s >>>> %s", fileNameToSend, fileNameToSendSize);
      Serial.println(outStr);
      #endif
      // display sending file message on TFT
      tftDisplay.fillScreen(TFT_WHITE);
      tftMenu.DisplayBanner();
      tftMenu.SetFont(12);
      int textPosition[2];
      textPosition[0] = 0;
      textPosition[1] = tftMenu.fontHeight;
      sprintf(outStr, "Sending %s...(%d)", fileNameToSend, attemptCount + 1);
      sprintf(sendLogFileName, "%s", fileNameToSend );
      tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
      textPosition[1] += tftMenu.fontHeight;
      // when debug display is on, show the WiFi + FTP credentials in use;
      // otherwise just the file name is shown
      if (debugDisplay)
      {
        sprintf(outStr, "WiFi %s  pass %s", SSID, PASSWORD);
        tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
        textPosition[1] += tftMenu.fontHeight;
        sprintf(outStr, "FTP user %s  pass %s", FTP_USER, FTP_PASS);
        tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
        textPosition[1] += tftMenu.fontHeight;
        sprintf(outStr, "FTP port %d", ftpClient.ftpListenerPort);
        tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
        textPosition[1] += tftMenu.fontHeight;
      }
      // reserve this line for the live upload progress (overwritten in place by
      // UploadProgressTFT during the transfer); Sent/Result go below it
      progressY = textPosition[1];
      textPosition[1] += tftMenu.fontHeight;
      // send the file to the FTP server
      char statusStr[256];
      sendResult = ftpClient.UploadFileFromSDtoFTPServer(fileNameToSend, fileNameToSend, statusStr, attemptCount > 0);
      // display result on TFT
      sprintf(outStr, "Sent %s", fileNameToSend);
      tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);

      textPosition[1] += tftMenu.fontHeight;
      sprintf(outStr, "Result %s", sendResult ? "OK" : "ERROR");
      tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);

      textPosition[1] += tftMenu.fontHeight;
      sprintf(outStr, " %s",statusStr);
      tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);

      // retrying is pointless if the card was pulled during the send
      if (!sendResult)
      {
        SDCardCheck(true);
      }
      if(attemptCount >= FTP_SEND_MAX_ATTEMPTS - 1 || !sdReady)
      {
        if (!sdReady)
        {
          textPosition[1] += tftMenu.fontHeight;
          tftDisplay.drawString("SD card removed", textPosition[0], textPosition[1], GFXFF);
        }
        textPosition[1] += tftMenu.fontHeight;
        tftDisplay.drawString("Press any button to continue", textPosition[0], textPosition[1], GFXFF);
        textPosition[1] += tftMenu.fontHeight;
        tftMenu.WaitForAnyButton();
        break;
      }

      // On failure, hold the error briefly so it's readable, then retry. Retries
      // are fast now (WiFi stays up), so keep the pause short.
      if(!sendResult)
      {
        #ifdef DEBUG_VERBOSE
        Serial.print("Send attempt ");
        Serial.print(attemptCount + 1);
        Serial.print(" failed: ");
        Serial.println(statusStr);
        #endif
        delay(1000);
        // Two failures in a row: the WiFi link itself may be stale, so restart
        // the module rather than keep reusing it.
        if (attemptCount % 2 == 1)
        {
          textPosition[1] += tftMenu.fontHeight;
          tftDisplay.drawString("Restarting WiFi...", textPosition[0], textPosition[1], GFXFF);
          ftpClient.RestartWiFi();
        }
      }
      attemptCount++;
    }
    // Done retrying (success or gave up): drop WiFi now.
    ftpClient.keepWiFiAlive = false;
    ftpClient.FTPDisconnect();
    deviceState = DISPLAY_MENU;

    #ifdef DEBUG_VERBOSE
    Serial.println("Restart heartbeat timer after sending file");
    #endif
    timer.begin(SendHeartbeat, TIMER_1HZ);  // restart heartbeat after file send
}
//
//
//
void GetFileMenu()
{
    #ifdef DEBUG_VERBOSE
    Serial.println("GetFileMenu() - request file list from FTP server");
    #endif

    if (!RequireSDCard())  // the file is saved to the card
    {
        deviceState = DISPLAY_MENU;
        return;
    }
    // stop heartbeat during FTP activity (mirrors SendFile)
    timer.end();

    const int MAX_REMOTE_FILES = 64;
    String remoteNames[MAX_REMOTE_FILES];
    char statusStr[256];

    // let the user know we are reaching out to the server (this re-associates
    // WiFi and can take a few seconds)
    tftDisplay.fillScreen(TFT_WHITE);
    tftMenu.DisplayBanner();
    tftMenu.SetFont(12);
    tftDisplay.drawString("Getting file list...", 0, tftMenu.fontHeight, GFXFF);

    int fileCount = ftpClient.GetFTPServerFileList("/", remoteNames, MAX_REMOTE_FILES, statusStr);
    if (fileCount <= 0)
    {
        // statusStr holds "No files on server" or the error text
        tftMenu.NotImplementedScreen(statusStr);
        deviceState = DISPLAY_MENU;
        timer.begin(SendHeartbeat, TIMER_1HZ);
        return;
    }

    // build a selectable menu from the server file list (same pattern as
    // SelectLocalFile)
    TFTMenu::MenuChoice *filesMenu = (TFTMenu::MenuChoice*)calloc(fileCount, sizeof(TFTMenu::MenuChoice));
    if (!filesMenu)
    {
        tftMenu.NotImplementedScreen("Out of memory building list");
        deviceState = DISPLAY_MENU;
        timer.begin(SendHeartbeat, TIMER_1HZ);
        return;
    }
    for (int i = 0; i < fileCount; i++)
    {
        filesMenu[i].description = remoteNames[i];
        filesMenu[i].result = i;
    }

    int selectedIdx = tftMenu.MenuSelect(12, filesMenu, fileCount, 0);
    char remoteFile[96];
    strncpy(remoteFile, filesMenu[selectedIdx].description.c_str(), sizeof(remoteFile) - 1);
    remoteFile[sizeof(remoteFile) - 1] = '\0';
    free(filesMenu);

    // fetch to the top level of the microSD file system
    char localPath[128];
    sprintf(localPath, "/%s", remoteFile);

    bool getResult = false;
    int attemptCount = 0;
    while (!getResult)
    {
        tftDisplay.fillScreen(TFT_WHITE);
        tftMenu.DisplayBanner();
        tftMenu.SetFont(12);
        int textPosition[2];
        textPosition[0] = 0;
        textPosition[1] = tftMenu.fontHeight;
        sprintf(outStr, "Getting %s...(%d)", remoteFile, attemptCount + 1);
        tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);

        getResult = ftpClient.GetFileFromFTPServer(remoteFile, localPath, statusStr);

        textPosition[1] += tftMenu.fontHeight;
        sprintf(outStr, "Result %s", getResult ? "OK" : "ERROR");
        tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
        textPosition[1] += tftMenu.fontHeight;
        sprintf(outStr, " %s", statusStr);
        tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);

        if (getResult)
        {
            delay(2000);  // hold the success message briefly
            break;
        }

        SDCardCheck(true);
        if (attemptCount > 5 || !sdReady)
        {
            if (!sdReady)
            {
                textPosition[1] += tftMenu.fontHeight;
                tftDisplay.drawString("SD card removed", textPosition[0], textPosition[1], GFXFF);
            }
            textPosition[1] += tftMenu.fontHeight;
            tftDisplay.drawString("Press any button to continue", textPosition[0], textPosition[1], GFXFF);
            tftMenu.WaitForAnyButton();
            break;
        }

        // hold the error long enough to read before retrying (also a backoff)
        #ifdef DEBUG_VERBOSE
        Serial.print("Get attempt ");
        Serial.print(attemptCount + 1);
        Serial.print(" failed: ");
        Serial.println(statusStr);
        #endif
        delay(3000);
        attemptCount++;
    }

    deviceState = DISPLAY_MENU;

    #ifdef DEBUG_VERBOSE
    Serial.println("Restart heartbeat timer after file get");
    #endif
    timer.begin(SendHeartbeat, TIMER_1HZ);  // restart heartbeat after file get
}
//
//
//
void ChangeSettingsMenu()
{
    #ifdef DEBUG_EXTRA_VERBOSE
    Serial.println("ChangeSettingsMenu() - displaying settings menu");
    #endif
    int menuCount = 7;
    TFTMenu::MenuChoice settingsMenuChoices[7];
    settingsMenuChoices[0].description = currentDriver + String(" (current selected)");  // selected driver name from config.ini
    settingsMenuChoices[0].result = SELECT_DRIVER;
    settingsMenuChoices[1].description = "Delete log files";
    settingsMenuChoices[1].result = DELETE_LOG_FILES;
    settingsMenuChoices[2].description = "Delete all files";
    settingsMenuChoices[2].result = DELETE_ALL_FILES;
    settingsMenuChoices[3].description = "List files";
    settingsMenuChoices[3].result = LIST_FILES;
    settingsMenuChoices[4].description = "FTP Port";
    settingsMenuChoices[4].result = SELECT_FTP_PORT;
    settingsMenuChoices[5].description = "Debug display";
    settingsMenuChoices[5].result = SELECT_DEBUG;
    settingsMenuChoices[6].description = "Exit";
    settingsMenuChoices[6].result = DISPLAY_MENU;
    deviceState = tftMenu.MenuSelect(12, settingsMenuChoices, menuCount, SELECT_DRIVER);
    #ifdef DEBUG_EXTRA_VERBOSE
    Serial.print("ChangeSettingsMenu() - selected menu item: ");
    Serial.println(deviceState); 
    #endif
}
//
// send a timestamp heartbeat
//
void SendHeartbeat() 
{
  //while (canFD.events() > 0) 
  //{}
  CANFD_message_t msg;
  msg.len = 5;
  msg.id = CANID;
  msg.seq = 1;
  timeStampData.timestamp = millis();
  #ifdef DEBUG_EXTRA_VERBOSE
  Serial.printf("%d\tHeartbeat\n", timeStampData.timestamp);
  #endif
  msg.buf[0] = 1;
  for (uint8_t i = 1; i < msg.len; i++) 
  {
    msg.buf[i] = timeStampData.byteBuffer[i - 1];
  }
  canFD.write(msg);  // write to can3 mailbox 12
  // the heartbeat timer is the hub's 1 Hz tick while idle: GPS frames stopped -> LED off
  if (gpsSIV > 0 && millis() - lastGpsFrameMs >= GPS_LED_TIMEOUT_MS)
  {
    gpsSIV = 0;
    ShowGPSStatus(gpsStatus, gpsSIV);
  }
}
//
// CAN mailbox message handlers
//
// A2D node message
//
//
// A2D node(s) - mask message, logged as a length-prefixed record of exactly the bytes the masks
// describe (the CAN FD frame is padded up to a valid length)
//
void CAN_A2DMessage(const CANFD_message_t &msg)
{
  if (msg.len < AD_MASK_HEADER_SIZE)
  {
    return;
  }
  uint8_t analogMask = msg.buf[AD_MASK_OFFSET_ANALOG];
  uint8_t length = AD_MASK_LEN(analogMask);
  if (msg.len < length)
  {
    return;   // shorter than its masks say - not a mask message (an old AD_v2 node?)
  }
  #ifdef DEBUG_EXTRA_VERBOSE
  uint32_t timestamp;
  memcpy(&timestamp, msg.buf, sizeof(timestamp));
  int used = sprintf(outStr, "%lu\t0x%02X\tA2D\tanalog 0x%02X digital 0x%02X bits 0x%02X\t",
                     (unsigned long)timestamp, (int)msg.id, analogMask,
                     msg.buf[AD_MASK_OFFSET_DIGITAL], msg.buf[AD_MASK_OFFSET_BITS]);
  for (int offset = AD_MASK_HEADER_SIZE; offset + 1 < length; offset += 2)
  {
    used += sprintf(outStr + used, "%04u ", (unsigned int)(msg.buf[offset] | (msg.buf[offset + 1] << 8)));
  }
  Serial.println(outStr);
  #endif
  if (!logData)
  {
    return;
  }
  LogWriteRecord((uint8_t)msg.id, msg.buf, length);
}
//
// Accelerometer node message
//
void CAN_AccelMessage(const CANFD_message_t &msg) 
{
  // accel + gyro node: same id, longer message (CAN FD rounds 28 bytes up to 32 on the wire)
  if (msg.len >= IMU_GYRO_SIZE)
  {
    memcpy(imuGyroData.dataBuffer, msg.buf, IMU_GYRO_SIZE);
    #ifdef DEBUG_EXTRA_VERBOSE
    sprintf(outStr, "%ld\t0x%02X\tIMU\t%0.4f\t%0.4f\t%0.4f\tGYRO\t%0.3f\t%0.3f\t%0.3f",
            imuGyroData.dataStructure.timestamp,
            (int)msg.id,
            imuGyroData.dataStructure.accel[0],
            imuGyroData.dataStructure.accel[1],
            imuGyroData.dataStructure.accel[2],
            imuGyroData.dataStructure.gyro[0],
            imuGyroData.dataStructure.gyro[1],
            imuGyroData.dataStructure.gyro[2]);
    Serial.println(outStr);
    #endif
    if (!logData)
    {
      return;
    }
    LogWriteByte((uint8_t)IMU_GYRO_LOG_ID);
    LogWrite(imuGyroData.dataBuffer, IMU_GYRO_SIZE);
    return;
  }
  // accel-only node
  memcpy(imuData.dataBuffer, msg.buf, IMU_SIZE);
  #ifdef DEBUG_EXTRA_VERBOSE
  sprintf(outStr, "%ld\t0x%02X\tIMU\t%0.4f\t%0.4f\t%0.4f",
          imuData.dataStructure.timestamp,
          (int)msg.id,
          imuData.dataStructure.accel[0],
          imuData.dataStructure.accel[1],
          imuData.dataStructure.accel[2]);
  Serial.println(outStr);
  #endif
  if (!logData) 
  {
    return;
  }
  LogWriteByte((uint8_t)0x40);
  LogWrite(imuData.dataBuffer, IMU_SIZE);
}
//
// GPS node message
//
void CAN_GPSMessage(const CANFD_message_t &msg)
{
  if (msg.id == RTK_STATUS_ID)
  {
    CAN_GpsRtkStatus(msg);
    return;
  }
  if (msg.id != 0x50)
  {
    return;   // nothing else is defined in the GPS range
  }
  // copy data to buffer - the extended message starts with the basic layout, so gpsData
  // holds the common fields either way (CAN FD sends the 38-byte message as 48)
  bool extended = (msg.len >= GPS_EX_SIZE);
  memcpy(gpsData.dataBuffer, msg.buf, GPS_SIZE);
  if (extended)
  {
    memcpy(gpsExData.dataBuffer, msg.buf, GPS_EX_SIZE);
  }
  gpsSIV = (int)gpsData.dataStructure.SIV;
  lastGpsFrameMs = millis();
  #ifdef DEBUG_EXTRA_VERBOSE
  sprintf(outStr, "%ld\t0x%02X\tGPS\t%lu\t%d/%d/%d %d:%d:%d\tLAT\t%0.7F\tLONG\t%0.7F\tCOURSE\t%0.5F\tSPEED\t%0.3F\tSIV\t%d",
          millis(),
          (int)msg.id,
          gpsData.dataStructure.timestamp,
          gpsData.dataStructure.gpsDay,
          gpsData.dataStructure.gpsMonth,
          gpsData.dataStructure.gpsYear,
          gpsData.dataStructure.gpsHour,
          gpsData.dataStructure.gpsMinute,
          gpsData.dataStructure.gpsSecond,
          (float)gpsData.dataStructure.latitude / 10000000.0F,
          (float)gpsData.dataStructure.longitude / 10000000.0F,
          gpsData.dataStructure.course / 100000.0F,
          gpsData.dataStructure.speed / 1000.0F,  // ground speed, mm/s -> m/s
          gpsData.dataStructure.SIV);
  Serial.print(outStr);
  if (extended)
  {
    sprintf(outStr, "\tTOW\t%lu\tHACC\t%0.3F\tFIX\t%d\tRTK\t%d",
            (unsigned long)gpsExData.dataStructure.iTOW,
            gpsExData.dataStructure.hAcc / 1000.0F,  // mm -> m
            gpsExData.dataStructure.fixType,
            gpsExData.dataStructure.carrSoln);
    Serial.print(outStr);
  }
  Serial.println();
  #endif
  // if not logging, check for valid RTC time. if not valid, set it
  if (!logData) 
  {
    ShowGPSStatus(gpsStatus, gpsSIV);
    if (!timeValid)
    {
      // GPS time is UTC. Convert to a time_t, add the configured timezone offset
      // (local = UTC + offset), then set the system clock to local time so SD
      // file timestamps (via DateTimeProvider) are local.
      tmElements_t tm;
      tm.Year   = (gpsData.dataStructure.gpsYear > 99)
                    ? (gpsData.dataStructure.gpsYear - 1970)   // full year e.g. 2025
                    : (gpsData.dataStructure.gpsYear + 30);    // 2-digit year e.g. 25
      tm.Month  = gpsData.dataStructure.gpsMonth;
      tm.Day    = gpsData.dataStructure.gpsDay;
      tm.Hour   = gpsData.dataStructure.gpsHour;
      tm.Minute = gpsData.dataStructure.gpsMinute;
      tm.Second = gpsData.dataStructure.gpsSecond;
      time_t local = makeTime(tm) + UTC_OFFSET_SECONDS;
      setTime(local);
      //#ifdef DEBUG_VERBOSE
      sprintf(outStr, "Update system date/time from GPS (UTC%+ldh): %02d/%02d/%04d %02d:%02d:%02d",
              UTC_OFFSET_SECONDS / 3600,
              month(local), day(local), year(local),
              hour(local), minute(local), second(local));
      Serial.println(outStr);
      //#endif
      timeValid = true;
    }
    return;
  }
  if (extended)
  {
    LogWriteByte((uint8_t)GPS_EX_LOG_ID);
    LogWrite(gpsExData.dataBuffer, GPS_EX_SIZE);
    return;
  }
  LogWriteByte((uint8_t)0x50);
  LogWrite(gpsData.dataBuffer, GPS_SIZE);
}
//
// GPS-RTK node status - its NTRIP bridge's state once a second, logged as a length-prefixed record
//
void CAN_GpsRtkStatus(const CANFD_message_t &msg)
{
  if (msg.len < RTK_STATUS_SIZE)
  {
    return;
  }
  // not printed - the analyzer (N) shows it
  if (!logData)
  {
    return;
  }
  LogWriteRecord((uint8_t)msg.id, msg.buf, RTK_STATUS_SIZE);
}
//
// IR tire temp node message
//
void CAN_TireIRMessage(const CANFD_message_t &msg) 
{
  // copy data to buffer
  memcpy(irData.dataBuffer, msg.buf, IR_SIZE);
  #ifdef DEBUG_EXTRA_VERBOSE
  sprintf(outStr, "%lu\t0x%08luX\tIR\t", irData.dataStructure.timestamp, msg.id);
  Serial.print(outStr);
  for (int idx = 0; idx < 8; idx++) 
  {
    Serial.print(irData.dataStructure.tempVal[idx]);
    Serial.print("\t");
  }
  Serial.println();
  #endif
  if (!logData) 
  {
    return;
  }
  LogWriteByte((uint8_t)msg.id);
  LogWrite(irData.dataBuffer, IR_SIZE);
}
//
// Shock position message
//
void CAN_ShockMessage(const CANFD_message_t &msg) 
{
  #ifdef DEBUG_EXTRA_VERBOSE
  Serial.print(millis());
  Serial.print("\tShock message not implemented");
  Serial.println();
  #endif
  if (!logData) 
  {
    return;
  }
}
//
// Wheel speed message
//
void CAN_WheelSpeedMessage(const CANFD_message_t &msg) 
{
  // copy data to buffer
  memcpy(speedData.dataBuffer, msg.buf, SPEED_SIZE);

  #ifdef DEBUG_EXTRA_VERBOSE
  sprintf(outStr, "%lu\t0x%08luX\tSPD\t%05lu", speedData.dataStructure.timestamp,
          msg.id,
          speedData.dataStructure.speedVal);
  Serial.println(outStr);
  #endif
  if (!logData) 
  {
    return;
  }
  LogWriteByte((uint8_t)msg.id);
  LogWrite(speedData.dataBuffer, SPEED_SIZE);
}
//
// RPM message
//
void CAN_RPMMessage(const CANFD_message_t &msg)
{
  if (msg.len < RPM_SIZE)
  {
    return;
  }
  // copy data to buffer
  memcpy(rpmData.dataBuffer, msg.buf, RPM_SIZE);

  #ifdef DEBUG_EXTRA_VERBOSE
  sprintf(outStr, "%lu\t0x%02X\tRPM\t%u\tPERIOD\t%lu\tSHIFT\t%u",
          (unsigned long)rpmData.dataStructure.timestamp,
          (unsigned int)msg.id,
          rpmData.dataStructure.rpm,
          (unsigned long)rpmData.dataStructure.periodUs,
          rpmData.dataStructure.shiftState);
  Serial.println(outStr);
  #endif
  if (!logData)
  {
    return;
  }
  LogWriteByte((uint8_t)0x90);
  LogWrite(rpmData.dataBuffer, RPM_SIZE);
}
//
// CAN (transfer) message
//
//
// hardwired OBD-II node - log the record with its CAN id as the record type. Only the ids the
// node defines are logged: the viewer reads a fixed size for each record type, so an unknown one
// would break the rest of the file
//
void CAN_CANMessage(const CANFD_message_t &msg)
{
  if (msg.len < OBD_RECORD_SIZE ||
      (msg.id != OBD_READING_ID && msg.id != OBD_STATUS_ID))
  {
    return;
  }
  #ifdef DEBUG_EXTRA_VERBOSE
  uint32_t timestamp;
  memcpy(&timestamp, msg.buf, sizeof(timestamp));
  sprintf(outStr, "%lu\t0x%02X\tOBD\t%02X %02X %02X %02X %02X %02X %02X %02X",
          (unsigned long)timestamp, (unsigned int)msg.id,
          msg.buf[4], msg.buf[5], msg.buf[6], msg.buf[7],
          msg.buf[8], msg.buf[9], msg.buf[10], msg.buf[11]);
  Serial.println(outStr);
  #endif
  if (!logData)
  {
    return;
  }
  LogWriteByte((uint8_t)msg.id);
  LogWrite(msg.buf, OBD_RECORD_SIZE);
}
//
// channel metadata - one length-prefixed record (0xE0) per configured A2D port, from the hub's
// CAN id (0x10), holding a line of text: "ad0.A6=analog, Brake Pressure, psi, 102, 921, 0, 2000".
// YamuraView names and scales AD<node>-A<port> / AD<node>-D<port> from it, and a viewer that
// doesn't know it skips it by its length.
//
void WriteChannelMetadata()
{
  char line[16 + CFG_AD_TEXT_LEN];
  for (int node = 0; node < CFG_AD_NODES; node++)
  {
    if (!adNodeConfig[node].present)
    {
      continue;
    }
    for (int port = 0; port < CFG_AD_PORTS; port++)
    {
      if (adNodeConfig[node].portText[port][0] == '\0')
      {
        continue;
      }
      int length = snprintf(line, sizeof(line), "ad%d.A%d=%s", node, port, adNodeConfig[node].portText[port]);
      if (length > 255)
      {
        length = 255;
      }
      LogWriteRecord(HUB_METADATA_ID, line, (uint8_t)length);
    }
  }
}
//
// GPS-RTK node: its ESP32's WiFi / correction service settings from [gpsrtk], when the CRC in
// the node's hello differs - in pieces, then an end frame with the length and CRC. Not while
// logging, not when the node has no ESP32 answering, and never printed (passwords).
//
void SendGpsRtkSettings(uint16_t nodeCrc, uint8_t configSource)
{
  if (!gpsRtkPresent || configSource == NODE_CONFIG_NO_BRIDGE || logData)
  {
    return;
  }
  uint16_t crc = NodeConfigCrc((const uint8_t *)gpsRtkText, gpsRtkTextLen);
  if (crc == nodeCrc)
  {
    return;   // up to date
  }
  CANFD_message_t frame;
  frame.id = NODE_CONFIG_BASE + GPSRTK_NODE_ID;
  frame.len = RTK_CONFIG_FRAME_SIZE;
  frame.seq = 1;
  for (uint16_t offset = 0; offset < gpsRtkTextLen; offset += RTK_CONFIG_PART_DATA)
  {
    uint16_t count = min((uint16_t)(gpsRtkTextLen - offset), (uint16_t)RTK_CONFIG_PART_DATA);
    memset(frame.buf, 0, sizeof(frame.buf));
    frame.buf[0] = NODE_MSG_CONFIG_PART;
    frame.buf[1] = (uint8_t)count;
    frame.buf[2] = (uint8_t)(offset & 0xFF);
    frame.buf[3] = (uint8_t)(offset >> 8);
    memcpy(frame.buf + RTK_CONFIG_PART_HEADER, gpsRtkText + offset, count);
    canFD.write(frame);
  }
  memset(frame.buf, 0, sizeof(frame.buf));
  frame.buf[0] = NODE_MSG_CONFIG_END;
  frame.buf[2] = (uint8_t)(gpsRtkTextLen & 0xFF);
  frame.buf[3] = (uint8_t)(gpsRtkTextLen >> 8);
  frame.buf[4] = (uint8_t)(crc & 0xFF);
  frame.buf[5] = (uint8_t)(crc >> 8);
  canFD.write(frame);
  Serial.printf("Config: sent [gpsrtk] to the GPS-RTK node - %u bytes, node CRC %04X, config.ini CRC %04X\n",
                gpsRtkTextLen, nodeCrc, crc);
}
//
// node hello: if config.ini has a section for the node and its configuration differs (by CRC),
// send it - but not while logging (the node saves it to flash, which can stall it for a moment).
// The node's next hello carries the new CRC, so nothing else needs tracking.
//
void CAN_NodeHello(const CANFD_message_t &msg)
{
  if (msg.len < NODE_HELLO_SIZE || msg.buf[0] != NODE_MSG_HELLO)
  {
    return;
  }
  uint32_t nodeId = msg.id - NODE_HELLO_BASE;
  uint16_t nodeCrc = (uint16_t)(msg.buf[2] | (msg.buf[3] << 8));
  if (nodeId == GPSRTK_NODE_ID)
  {
    SendGpsRtkSettings(nodeCrc, msg.buf[4]);
    return;
  }
  // A2D nodes (0x30-0x3F)
  if (nodeId < 0x30 || nodeId > 0x3F)
  {
    return;
  }
  int node = nodeId - 0x30;
  const AdNodeConfig& cfg = adNodeConfig[node];
  if (!cfg.present)
  {
    return;   // no [adN] section - the node keeps its own configuration
  }
  // rate (LE) + port modes - the bytes the CRC covers, as in AD_Config_Settings
  uint8_t settings[2 + CFG_AD_PORTS];
  settings[0] = (uint8_t)(cfg.rateMs & 0xFF);
  settings[1] = (uint8_t)(cfg.rateMs >> 8);
  memcpy(settings + 2, cfg.portMode, CFG_AD_PORTS);
  uint16_t crc = NodeConfigCrc(settings, sizeof(settings));
  if (crc == nodeCrc)
  {
    return;   // up to date
  }
  if (logData)
  {
    return;   // sent on a hello after logging stops
  }
  CANFD_message_t reply;
  reply.id = NODE_CONFIG_BASE + nodeId;
  reply.len = AD_CONFIG_MSG_SIZE;
  reply.seq = 1;
  memset(reply.buf, 0, sizeof(reply.buf));
  reply.buf[0] = NODE_MSG_CONFIG;
  memcpy(reply.buf + 2, settings, sizeof(settings));
  reply.buf[2 + sizeof(settings)] = (uint8_t)(crc & 0xFF);
  reply.buf[3 + sizeof(settings)] = (uint8_t)(crc >> 8);
  canFD.write(reply);
  Serial.printf("Config: sent [ad%d] to node 0x%02lX - %u ms, node CRC %04X, config.ini CRC %04X\n",
                node, (unsigned long)nodeId, cfg.rateMs, nodeCrc, crc);
}
//
// Bluetooth node - log the record with its CAN id as the record type. Only the ids the node
// defines are logged: the viewer reads a fixed size for each record type, so an unknown one
// would break the rest of the file
//
void CAN_BTMessage(const CANFD_message_t &msg)
{
  if (msg.len < BT_RECORD_SIZE ||
      (msg.id != BT_OBD_ID && msg.id != BT_TPMS_ID && msg.id != BT_STATUS_ID))
  {
    return;
  }
  #ifdef DEBUG_EXTRA_VERBOSE
  uint32_t timestamp;
  memcpy(&timestamp, msg.buf, sizeof(timestamp));
  sprintf(outStr, "%lu\t0x%02X\tBT\t%02X %02X %02X %02X %02X %02X %02X %02X",
          (unsigned long)timestamp, (unsigned int)msg.id,
          msg.buf[4], msg.buf[5], msg.buf[6], msg.buf[7],
          msg.buf[8], msg.buf[9], msg.buf[10], msg.buf[11]);
  Serial.println(outStr);
  #endif
  if (!logData)
  {
    return;
  }
  LogWriteByte((uint8_t)msg.id);
  LogWrite(msg.buf, BT_RECORD_SIZE);
}
//
//
//
void ShowGPSStatus(bool gpsActive, int gpsSIV) 
{
  #ifdef DEBUG_VERBOSE
   Serial.printf("ShowGPSStatus() SIV %02d\n", gpsSIV);
  #endif

  if(gpsSIV <= 0)
  {
    digitalWrite(GPS_STATUS_LED, LOW);
  }
  else
  {
    digitalWrite(GPS_STATUS_LED, HIGH); 
  }
}
//
// get next log file index from files on uSD
// assumes all files are at the / level, does not search subfolders
//
int GetNextLogFileIdx() 
{
  int logIdx = 0;
  File dir = SD.open("/");
  while (true) 
  {
    File entry = dir.openNextFile();
    // done
    if (!entry) 
    {
      break;
    }
    // skip subfolders
    else if (entry.isDirectory()) 
    {
      continue;
    }
    String fileName = entry.name();
    // Count this driver's existing logs (or "sdLog" files if no driver chosen)
    // so the next index continues that driver's sequence.
    if (fileName.startsWith(LogFilePrefix()))
    {
      logIdx++;
    }
  }
  return logIdx;
}
///
///
///
void StopLogging()
{
    // stop accepting data, write the buffer, truncate the pre-allocated file to
    // its real length and close it
    logData = false;
    bool writeError = LogWriteError();
    float sizeKB = (float)LogClose() / 1000.0;
    digitalWrite(RECORDING_LED, LOW);  // turn off recording LED
    sprintf(outStr, "Logging stopped");
    tftMenu.DrawString(outStr, tftMenu.textPosition[0], tftMenu.textPosition[1], GFXFF);
    #ifdef DEBUG_VERBOSE
    Serial.printf("End logging  at %dms to file %s (%0.3f KB)%s\n", millis(), sendLogFileName, sizeKB,
                  writeError ? " - SD WRITE ERROR" : "");
    #endif
    tftDisplay.fillScreen((uint16_t)~TFT_RED);
    tftDisplay.setRotation(1);
    tftMenu.DisplayBanner();
    tftDisplay.setFreeFont(FSS12);
    int16_t fontHeight = tftDisplay.fontHeight(GFXFF);
    int16_t textPosition[2];
    textPosition[0] = tftMenu.textPosition[0];
    textPosition[1] = tftMenu.fontHeight * 2;
    tftDisplay.setTextColor((uint16_t)~TFT_BLACK, (uint16_t)~TFT_RED);
    sprintf(outStr, "STOP LOGGING at %lu", millis());
    tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
    textPosition[1] += fontHeight;
    sprintf(outStr, "%s (%0.3f KB)", sendLogFileName, sizeKB);
    tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
    textPosition[1] += fontHeight;
    if (writeError)
    {
        sprintf(outStr, "SD WRITE ERROR - data lost");
        tftDisplay.drawString(outStr, textPosition[0], textPosition[1], GFXFF);
        textPosition[1] += fontHeight;
    }

    delay(10000);  // wait 10 seconds before returning to menu
    //tftDisplay.drawString("Press any button to continue", textPosition[0], textPosition[1], GFXFF);
    //textPosition[1] += fontHeight;
    //tftMenu.WaitForAnyButton();
    deviceState = DISPLAY_MENU;
}
//
// select file from screen
// list files on screen, use buttons to move selection up, down, and select
// return file name selected
// could add dive into subdirectories, return to parent directory (later)
//
void SelectLocalFile(char *selectedFile) 
{
    root = SD.open("/");
    int fileCount = CountFiles(root);
    #ifdef DEBUG_VERBOSE
    Serial.print("files in / ");
    Serial.println(fileCount);
    Serial.println("Create menu...");
    #endif
    TFTMenu::MenuChoice *filesMenu = (TFTMenu::MenuChoice*)calloc(fileCount, sizeof(TFTMenu::MenuChoice));
    #ifdef DEBUG_EXTRA_VERBOSE
    Serial.println("Load names to menu...");
    #endif
    root = SD.open("/");
    LoadLocalFileMenu(root, filesMenu);
    #ifdef DEBUG_EXTRA_VERBOSE
    Serial.println("Run menu...");
    #endif
    int selectedFileIdx = tftMenu.MenuSelect(12, filesMenu, fileCount, 0);
    #ifdef DEBUG_EXTRA_VERBOSE
    Serial.print("Returned index:\t");
    Serial.println(selectedFileIdx);
    Serial.print("Returned selection:\t");
    Serial.println(filesMenu[selectedFileIdx].description);
    #endif  
    int spaceIdx = filesMenu[selectedFileIdx].description.indexOf(".");
    spaceIdx = filesMenu[selectedFileIdx].description.indexOf(" ", spaceIdx);
    strcpy(sendLogFileName, filesMenu[selectedFileIdx].description.substring(0, spaceIdx).c_str());
    strcpy(selectedFile, sendLogFileName);
    free(filesMenu);
    #ifdef DEBUG_VERBOSE
    Serial.print("File name to send:\t>>>>>");
    Serial.print(selectedFile);
    Serial.println("<<<<<");
    #endif
}
//
//
//
int CountFiles(File dir) 
{
  int fileCount = 0;
  while (true) 
  {
    File entry = dir.openNextFile();
    if (!entry) 
    {
      break;
    }
    if (entry.isDirectory()) 
    {
      continue;
    } 
    else 
    {
      fileCount++;
    }
    entry.close();
  }
  return fileCount;
}
//
//
//
void ListFiles(File dir) 
{
  Serial.println("===== list files ======");
  while (true) 
  {
    File entry = dir.openNextFile();
    if (!entry) 
    {
      break;
    }
    if (entry.isDirectory()) 
    {
      Serial.print("DIR : ");
      Serial.println(entry.name());

      continue;
    } 
    else 
    {
      Serial.print("FILE: "); 
      Serial.println(entry.name());
    }
    entry.close();
  }
  Serial.println("=======================");
}
//
//
//
void DeleteLogFiles(File dir)
{
  while (true) 
  {
    File entry = dir.openNextFile();
    if (!entry) 
    {
      break;
    }
    String fileName = entry.name();
    if (entry.isDirectory()) 
    {
      Serial.print("DIR (skip) : ");
      Serial.println(entry.name());
      continue;
    } 
    else if((fileName.endsWith(".yl5")) ||
            (fileName.endsWith(".ylg")))
    {
      Serial.print("DELETE FILE: "); 
      Serial.println(fileName);
      SD.remove(entry.name());
    }
    entry.close();
  }
  Serial.println("===== remaining files =====");
  dir.rewindDirectory();
  ListFiles(dir);
}
//
//
//
void DeleteAllFiles(File dir)
{
  while (true) 
  {
    File entry = dir.openNextFile();
    if (!entry) 
    {
      break;
    }
    String fileName = entry.name();
    if (entry.isDirectory()) 
    {
      #ifdef DEBUG_VERBOSE
      Serial.print("DIR (skip) : ");
      Serial.println(entry.name());
      #endif
      continue;
    } 
    else if (fileName.endsWith(".ini"))  // don't delete config.ini
    {
      #ifdef DEBUG_VERBOSE
      Serial.print(fileName);
      Serial.println(" (skip config file)");
      #endif
      continue;
    }
    else
    {
      #ifdef DEBUG_VERBOSE
      Serial.print("DELETE FILE: "); 
      Serial.println(fileName);
      #endif
      SD.remove(entry.name());
    }
    entry.close();
  }
  #ifdef DEBUG_VERBOSE
  Serial.println("===== remaining files =====");
  dir.rewindDirectory();
  ListFiles(dir);
  #endif
}
//
//
//
void LoadLocalFileMenu(File dir, TFTMenu::MenuChoice *filesMenu) 
{
  int fileIdx = 0;
  while (true) 
  {
    File entry = dir.openNextFile();
    if (!entry) 
    {
      break;
    }
    if (entry.isDirectory()) 
    {
      continue;
    } 
    else 
    {
      sprintf(outStr, "%s %0.3fKB", entry.name(), (float)entry.size() / 1000.0);
      filesMenu[fileIdx].description = outStr;  //entry.name();
      filesMenu[fileIdx].result = fileIdx;
      #ifdef DEBUG_VERBOSE
      Serial.print("Menu entry ");
      Serial.print(fileIdx);
      Serial.print(" ");
      Serial.print(filesMenu[fileIdx].description);
      Serial.print(" ");
      Serial.println(filesMenu[fileIdx].description);
      #endif
      fileIdx++;
    }
    entry.close();
  }
}
//
// select FTP port
//
void SelectFtpPort()
{
    TFTMenu::MenuChoice ftpPortMenuChoices[3];
    ftpPortMenuChoices[0].description = "Port 21";
    ftpPortMenuChoices[0].result = 21;  
    ftpPortMenuChoices[1].description = "Port 2121";
    ftpPortMenuChoices[1].result = 2121;
    ftpPortMenuChoices[2].description = "Port 2021";
    ftpPortMenuChoices[2].result = 2021;
    int selectedPort = tftMenu.MenuSelect(12, ftpPortMenuChoices, 3, 0);
    if (selectedPort != ftpClient.ftpListenerPort)
    {
        ftpClient.ftpListenerPort = selectedPort;
        // persist the change so it survives a power cycle
        SaveFtpPortToConfig("/config.ini", selectedPort);
    }
}
//
// turn the debug display (WiFi/FTP credentials on the Sending screen) on or off
//
void SelectDebugDisplay()
{
    TFTMenu::MenuChoice debugMenuChoices[2];
    debugMenuChoices[0].description = "Debug display OFF";
    debugMenuChoices[0].result = 0;
    debugMenuChoices[1].description = "Debug display ON";
    debugMenuChoices[1].result = 1;
    debugDisplay = (tftMenu.MenuSelect(12, debugMenuChoices, 2, debugDisplay ? 1 : 0) != 0);
    #ifdef DEBUG_VERBOSE
    Serial.print("Debug display ");
    Serial.println(debugDisplay ? "ON" : "OFF");
    #endif
}
//
// list SD files on the TFT as a menu; the selection is informational only -
// any choice just returns to the settings menu
//
void ListFilesMenu()
{
    root = SD.open("/");
    int fileCount = CountFiles(root);
    if (fileCount <= 0)
    {
        tftMenu.NotImplementedScreen("No files on SD card");
        deviceState = CHANGE_SETTINGS;
        return;
    }

    TFTMenu::MenuChoice *filesMenu = (TFTMenu::MenuChoice*)calloc(fileCount, sizeof(TFTMenu::MenuChoice));
    if (!filesMenu)
    {
        tftMenu.NotImplementedScreen("Out of memory building list");
        deviceState = CHANGE_SETTINGS;
        return;
    }
    root = SD.open("/");
    LoadLocalFileMenu(root, filesMenu);

    tftMenu.MenuSelect(12, filesMenu, fileCount, 0);  // selection ignored
    free(filesMenu);

    deviceState = CHANGE_SETTINGS;  // back to the settings menu
}
//
// Track the SD card. SD.mediaPresent() asks a mounted card for its status, and
// with no card mounted it reads the slot's DAT3 line (a card pulls it high) and
// re-mounts the card when one appears. Polls at most every SD_POLL_MS unless
// forced. Returns true when the card was removed or inserted since last time.
//
bool SDCardCheck(bool force)
{
    static uint32_t lastPollMs = 0;
    uint32_t now = millis();
    if (!force && (uint32_t)(now - lastPollMs) < SD_POLL_MS)
    {
        return false;
    }
    lastPollMs = now;
    bool present = SD.mediaPresent();
    if (present == sdReady)
    {
        return false;
    }
    sdReady = present;
    if (present)
    {
        Serial.println("SD card inserted - mounted");
        // the card may be a different one - pick up its settings and driver list
        LoadConfigFromSD("/config.ini");
        ftpClient.ftpListenerPort = FTP_PORT;
    }
    else
    {
        Serial.println("SD card removed");
    }
    return true;
}
//
// MenuSelect idle hook for the main menu (needs a no-argument function)
//
bool SDCardCheckIdle()
{
    return SDCardCheck(false);
}
//
// Call before anything that uses the card. With no card, shows an "insert card"
// screen and waits for one (returns true) or for a button press (returns false).
//
bool RequireSDCard()
{
    SDCardCheck(true);
    if (sdReady)
    {
        return true;
    }
    tftDisplay.fillScreen(TFT_WHITE);
    tftMenu.DisplayBanner();
    tftMenu.SetFont(12);
    int y = tftMenu.fontHeight;
    tftDisplay.drawString("No SD card", 0, y, GFXFF);
    y += tftMenu.fontHeight * 2;
    tftDisplay.drawString("Insert a card to continue,", 0, y, GFXFF);
    y += tftMenu.fontHeight;
    tftDisplay.drawString("or press any button to cancel", 0, y, GFXFF);
    for (int btnIdx = 0; btnIdx < TFTMenu::buttonCount; btnIdx++)
    {
        tftMenu.buttons[btnIdx].buttonReleased = false;
    }
    while (true)
    {
        SDCardCheck();
        if (sdReady)
        {
            y += tftMenu.fontHeight * 2;
            tftDisplay.drawString("SD card ready", 0, y, GFXFF);
            delay(1000);
            return true;
        }
        tftMenu.CheckButtons(millis());
        for (int btnIdx = 0; btnIdx < TFTMenu::buttonCount; btnIdx++)
        {
            if (tftMenu.buttons[btnIdx].buttonReleased)
            {
                tftMenu.buttons[btnIdx].buttonReleased = false;
                return false;
            }
        }
        delay(20);
    }
}
//
// The card was pulled while logging: stop, drop the file and say what happened.
// Whatever was flushed before the removal is usually on the card; the file is
// not truncated, so its clusters past the end stay allocated (chkdsk/fsck can
// reclaim them).
//
void SDCardLostDuringLogging()
{
    logData = false;
    float sizeKB = (float)LogAbort() / 1000.0;
    digitalWrite(RECORDING_LED, LOW);
    Serial.printf("SD card removed while logging to %s - logging stopped (%0.3f KB sent to card)\n",
                  sendLogFileName, sizeKB);

    tftDisplay.fillScreen((uint16_t)~TFT_RED);
    tftDisplay.setRotation(1);
    tftMenu.DisplayBanner();
    tftDisplay.setFreeFont(FSS12);
    int16_t fontHeight = tftDisplay.fontHeight(GFXFF);
    int16_t x = tftMenu.textPosition[0];
    int16_t y = tftMenu.fontHeight * 2;
    tftDisplay.setTextColor((uint16_t)~TFT_BLACK, (uint16_t)~TFT_RED);
    tftDisplay.drawString("SD CARD REMOVED", x, y, GFXFF);
    y += fontHeight;
    tftDisplay.drawString("Logging stopped", x, y, GFXFF);
    y += fontHeight;
    sprintf(outStr, "%s may be incomplete", sendLogFileName);
    tftDisplay.drawString(outStr, x, y, GFXFF);
    y += fontHeight;
    tftDisplay.drawString("Press any button to continue", x, y, GFXFF);
    tftMenu.WaitForAnyButton();
    tftDisplay.setTextColor(TFT_BLACK, TFT_WHITE);
    deviceState = DISPLAY_MENU;
}
//
//
//
void DateTimeProvider(uint16_t* date, uint16_t* time)
{
  #ifdef DEBUG_VERBOSE
  Serial.printf("DateTimeProvider() - %02d/%02d/%04d %02d:%02d:%02d\n", month(), day(), year(), hour(), minute(), second());
  #endif
  // Return canonical FAT date and time format
  *date = FAT_DATE(year(), month(), day());
  *time = FAT_TIME(hour(), minute(), second());
}
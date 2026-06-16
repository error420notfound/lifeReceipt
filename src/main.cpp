#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <WiFiUdp.h>
#include <NTPClient.h>
#include <HardwareSerial.h>
#include <WiFiManager.h>
#include <ESPmDNS.h>
#include <esp_system.h>
#include <LittleFS.h>
#include <ArduinoJson.h>

// === Function Declarations ===
void setupWebServer();
void handleSubmit();
void handleSubmitGet();
void handleGetSettings();
void handlePostSettings();
void handle404();
String getFormattedDateTime();
String formatCustomDate(String customDate);
void initializePrinter();
void printReceipt();
void printServerInfo();
void printQRCode();
void setInverse(bool enable);
void printLine(String line);
void advancePaper(int lines);
void printWrappedUpsideDown(String text);
void setUpsideDown(bool enable);
void printCentered(String text);
void updateLED();
void ledOn();
void ledOff();
void loadConfig();
void saveConfig();
void loadReminders();
bool saveReminders();
void handleGetReminders();
void handlePostReminder();
void handleDeleteReminder();
void checkAndFireReminders();
void printReminder(int index);

// === Time Configuration ===
// IST is UTC + 5:30 (19800 seconds)
const long utcOffsetInSeconds = 19800;
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "pool.ntp.org", utcOffsetInSeconds, 60000);

// === Web Server ===
WebServer server(80);

// === Captive Portal DNS ===
DNSServer dnsServer;
const byte DNS_PORT = 53;

// === LED Configuration ===
#define LED_PIN 2
unsigned long ledBlinkStartTime  = 0;
unsigned long previousToggleTime = 0;
const unsigned long ledBlinkDuration = 1000;
const unsigned long blinkInterval    = 200;
bool ledBlinking = false;
bool ledState    = LOW;

// === Printer Setup ===
#define PRINTER_RX 16
#define PRINTER_TX 17
HardwareSerial printer(2); // Using Hardware Serial 2
const int maxCharsPerLine = 32;

// === Storage for form data ===
struct Receipt {
  String message;
  String timestamp;
  bool hasData;
};
Receipt currentReceipt = {"", "", false};

// === Device Configuration ===
struct DeviceConfig {
  String deviceName;
  int paperAdvanceBefore;
  int paperAdvanceAfter;
};
DeviceConfig deviceConfig;

// === Reminders ===
#define MAX_REMINDERS 20

struct Reminder {
  uint32_t id;
  char     message[201];
  uint32_t eventTimestamp;
  int32_t  reminderOffset;   // 0, -300, or -900 seconds
  uint32_t triggerTimestamp;
  bool     triggered;
};

Reminder reminders[MAX_REMINDERS];
int      reminderCount = 0;

struct PendingReminder { int index; bool hasData; };
PendingReminder pendingReminder = {-1, false};

void loadConfig() {
  if (!LittleFS.exists("/config.json")) {
    deviceConfig.deviceName = DEVICE_NAME_DEFAULT;
    deviceConfig.paperAdvanceBefore = 1;
    deviceConfig.paperAdvanceAfter = 1;
    Serial.println("No config found, using defaults.");
    return;
  }
  File f = LittleFS.open("/config.json", "r");
  if (!f) {
    deviceConfig.deviceName = DEVICE_NAME_DEFAULT;
    deviceConfig.paperAdvanceBefore = 1;
    deviceConfig.paperAdvanceAfter = 1;
    return;
  }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) {
    deviceConfig.deviceName = DEVICE_NAME_DEFAULT;
    deviceConfig.paperAdvanceBefore = 1;
    deviceConfig.paperAdvanceAfter = 1;
    return;
  }
  deviceConfig.deviceName = doc["deviceName"] | DEVICE_NAME_DEFAULT;
  deviceConfig.paperAdvanceBefore = doc["paperAdvanceBefore"] | 1;
  deviceConfig.paperAdvanceAfter = doc["paperAdvanceAfter"] | 1;
  Serial.print("Config loaded. Device: "); Serial.println(deviceConfig.deviceName);
}

void saveConfig() {
  File f = LittleFS.open("/config.json", "w");
  if (!f) { Serial.println("Failed to open config for write"); return; }
  JsonDocument doc;
  doc["deviceName"] = deviceConfig.deviceName;
  doc["paperAdvanceBefore"] = deviceConfig.paperAdvanceBefore;
  doc["paperAdvanceAfter"] = deviceConfig.paperAdvanceAfter;
  serializeJson(doc, f);
  f.close();
  Serial.println("Config saved.");
}

void loadReminders() {
  reminderCount = 0;
  if (!LittleFS.exists("/reminders.json")) {
    Serial.println("No reminders.json, starting empty.");
    return;
  }
  File f = LittleFS.open("/reminders.json", "r");
  if (!f) { Serial.println("Failed to open reminders.json for read."); return; }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) {
    Serial.print("reminders.json parse error: "); Serial.println(err.c_str());
    return;
  }
  JsonArray arr = doc["reminders"].as<JsonArray>();
  for (JsonObject obj : arr) {
    if (reminderCount >= MAX_REMINDERS) break;
    Reminder& r = reminders[reminderCount];
    r.id               = obj["id"]               | (uint32_t)0;
    r.eventTimestamp   = obj["eventTimestamp"]   | (uint32_t)0;
    r.reminderOffset   = obj["reminderOffset"]   | (int32_t)0;
    r.triggerTimestamp = obj["triggerTimestamp"] | (uint32_t)0;
    r.triggered        = obj["triggered"]        | false;
    if (r.triggered) continue; // already fired before last reboot, discard it
    String msg         = obj["message"]          | String("");
    msg.toCharArray(r.message, sizeof(r.message));
    reminderCount++;
  }
  Serial.print("Loaded "); Serial.print(reminderCount); Serial.println(" reminder(s).");
}

bool saveReminders() {
  File f = LittleFS.open("/reminders.json", "w");
  if (!f) { Serial.println("Failed to open reminders.json for write."); return false; }
  JsonDocument doc;
  JsonArray arr = doc["reminders"].to<JsonArray>();
  for (int i = 0; i < reminderCount; i++) {
    Reminder& r = reminders[i];
    JsonObject obj = arr.add<JsonObject>();
    obj["id"]               = r.id;
    obj["message"]          = r.message;
    obj["eventTimestamp"]   = r.eventTimestamp;
    obj["reminderOffset"]   = r.reminderOffset;
    obj["triggerTimestamp"] = r.triggerTimestamp;
    obj["triggered"]        = r.triggered;
  }
  serializeJson(doc, f);
  f.close();
  return true;
}

void setup() {
  Serial.begin(115200);
  Serial.println("\n=== Life Receipt Printer Starting ===");

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  if (!LittleFS.begin(true)) {
    Serial.println("LittleFS mount failed - halting");
    while (true) delay(1000);
  }
  Serial.println("LittleFS mounted.");

  loadConfig();
  loadReminders();
  initializePrinter();

  // WiFiManager with custom Device Name parameter
  WiFiManager wifiManager;
  wifiManager.setTitle("SYS.RECEIPT CONFIG");
  wifiManager.setCustomHeadElement(
    "<style>"
    "body,div,p,h1,h2,h3,label,a,li{"
      "font-family:'Space Mono',Courier,monospace!important}"
    "body{background:#f8fafc!important;color:#020617!important}"
    ".wrap{background:#f8fafc!important}"
    "input[type=text],input[type=password]{"
      "background:#ffffff!important;color:#020617!important;"
      "border:1px solid #e4e4e7!important;font-family:inherit!important}"
    "button,input[type=submit]{"
      "background:#020617!important;color:#f8fafc!important;"
      "border:none!important;font-family:inherit!important;cursor:pointer!important}"
    "</style>"
    "<link href='https://fonts.googleapis.com/css2?family=Space+Mono:wght@400;700&display=swap' rel='stylesheet'/>"
  );
  WiFiManagerParameter paramDeviceName("deviceName", "Device Name",
                                        deviceConfig.deviceName.c_str(), 64);
  wifiManager.addParameter(&paramDeviceName);

  if (!wifiManager.autoConnect("Life Receipt Setup")) {
    Serial.println("Failed to connect — printing message");
    setUpsideDown(true);
    advancePaper(3);
    printCentered("and follow the steps.");
    printCentered("\"Life Receipt Setup\"");
    printCentered("Connect to the network");
    printCentered("Please try again:");
    advancePaper(1);
    printCentered("Could not connect to WiFi.");
    advancePaper(1);
    setInverse(true);
    printCentered("CONNECTION FAILED");
    setInverse(false);
    advancePaper(2);
    delay(3000);
    ESP.restart();
  }

  // Save device name if user changed it in the portal
  String newName = String(paramDeviceName.getValue());
  if (newName.length() > 0 && newName != deviceConfig.deviceName) {
    deviceConfig.deviceName = newName;
    saveConfig();
  }
  // First-boot: write defaults if config file still missing
  if (!LittleFS.exists("/config.json")) {
    saveConfig();
  }

  Serial.println("WiFi connected");
  Serial.print("IP: "); Serial.println(WiFi.localIP());

  // Set up mDNS for easy access
  if (MDNS.begin("lifereceipt")) {
    Serial.println("mDNS: http://lifereceipt.local");
  }

  timeClient.begin();
  setupWebServer();
  server.begin();

  printServerInfo();
  Serial.println("=== Setup Complete ===");
}

void loop() {
  static bool firstLoop = true;
  static bool wasConnected = false;
  if (firstLoop) {
    wasConnected = (WiFi.status() == WL_CONNECTED);
    firstLoop = false;
  } else if (wasConnected && WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi lost — printing notice and restarting");
    setUpsideDown(true);
    advancePaper(3);
    printCentered("to reconnect.");
    printCentered("\"Life Receipt Setup\"");
    printCentered("Connect to:");
    advancePaper(1);
    printCentered("Lost WiFi connection.");
    advancePaper(1);
    setInverse(true);
    printCentered("WIFI DISCONNECTED");
    setInverse(false);
    advancePaper(2);
    delay(2000);
    ESP.restart();
  }
  wasConnected = (WiFi.status() == WL_CONNECTED);

  server.handleClient();
  timeClient.update();
  updateLED();

  checkAndFireReminders();

  if (pendingReminder.hasData) {
    printReminder(pendingReminder.index);
    // Remove the triggered reminder from the array (shift left)
    for (int j = pendingReminder.index; j < reminderCount - 1; j++)
      reminders[j] = reminders[j + 1];
    reminderCount--;
    pendingReminder = {-1, false};
    saveReminders();
  }

  if (currentReceipt.hasData) {
    printReceipt();
    currentReceipt.hasData = false;
  }
  delay(10);
}

// === Web Server Setup ===
void setupWebServer() {
  server.on("/", HTTP_GET, []() {
    File f = LittleFS.open("/index.html", "r");
    if (!f) { server.send(500, "text/plain", "index.html not found"); return; }
    server.sendHeader("Cache-Control", "public, max-age=3600");
    server.streamFile(f, "text/html");
    f.close();
  });
  server.on("/api/config", HTTP_GET, []() {
    JsonDocument doc;
    doc["deviceName"]   = deviceConfig.deviceName;
    doc["currentEpoch"] = (uint32_t)timeClient.getEpochTime();
    String json;
    serializeJson(doc, json);
    server.sendHeader("Cache-Control", "public, max-age=300");
    server.send(200, "application/json", json);
  });
  server.on("/api/settings", HTTP_GET, handleGetSettings);
  server.on("/api/settings", HTTP_POST, handlePostSettings);
  server.on("/api/submit", HTTP_POST, handleSubmit);
  server.on("/submit", HTTP_GET, handleSubmitGet);
  server.on("/api/reminders", HTTP_GET,    handleGetReminders);
  server.on("/api/reminders", HTTP_POST,   handlePostReminder);
  server.on("/api/reminders", HTTP_DELETE, handleDeleteReminder);
  // Serve static files with cache headers (fonts, SVG, etc.)
  server.serveStatic("/", LittleFS, "/", "public, max-age=31536000");  // 1 year for immutable assets
  server.onNotFound([]() {
    String path = server.uri();
    // Redirect /index.html → / (special case)
    if (path == "/index.html") {
      server.sendHeader("Location", "/", true);
      server.send(301, "text/plain", "");
      return;
    }
    // Redirect /page.html → /page (strip .html from URL)
    if (path.endsWith(".html")) {
      String clean = path.substring(0, path.length() - 5);
      server.sendHeader("Location", clean.length() > 0 ? clean : "/", true);
      server.send(301, "text/plain", "");
      return;
    }
    // Serve extensionless paths by appending .html (e.g., /about → about.html)
    if (path.indexOf('.') == -1) {
      File f = LittleFS.open(path + ".html", "r");
      if (f) {
        server.sendHeader("Cache-Control", "public, max-age=3600");
        server.streamFile(f, "text/html");
        f.close();
        return;
      }
    }
    server.send(404, "text/plain", "Not Found");
  });
}

// === Backend Handlers ===
void handleSubmit() {
  if (server.hasArg("message")) {
    currentReceipt.message = server.arg("message");
    currentReceipt.timestamp = getFormattedDateTime();
    currentReceipt.hasData = true;

    // Trigger LED blink sequence
    ledBlinkStartTime = millis();
    ledBlinking = true;

    server.send(200, "text/plain", "Success");
  } else {
    server.send(400, "text/plain", "Error");
  }
}

void handleSubmitGet() {
  if (server.hasArg("message")) {
    currentReceipt.message = server.arg("message");
    currentReceipt.timestamp = getFormattedDateTime();
    currentReceipt.hasData = true;

    ledBlinkStartTime = millis();
    ledBlinking = true;

    server.send(200, "text/plain", "Success");
  } else {
    server.send(400, "text/plain", "Error");
  }
}

void handle404() { server.send(404, "text/plain", "Not Found"); }

// === Reminder API Handlers ===

void handleGetReminders() {
  JsonDocument doc;
  JsonArray arr = doc["reminders"].to<JsonArray>();
  for (int i = 0; i < reminderCount; i++) {
    Reminder& r = reminders[i];
    JsonObject obj = arr.add<JsonObject>();
    obj["id"]               = r.id;
    obj["message"]          = r.message;
    obj["eventTimestamp"]   = r.eventTimestamp;
    obj["reminderOffset"]   = r.reminderOffset;
    obj["triggerTimestamp"] = r.triggerTimestamp;
    obj["triggered"]        = r.triggered;
  }
  String json;
  serializeJson(doc, json);
  server.send(200, "application/json", json);
}

void handlePostReminder() {
  if (!server.hasArg("message") || !server.hasArg("eventTimestamp") || !server.hasArg("offset")) {
    server.send(400, "application/json", "{\"error\":\"Missing required fields\"}");
    return;
  }

  String msgArg    = server.arg("message");
  String tsArg     = server.arg("eventTimestamp");
  String offsetArg = server.arg("offset");

  if (msgArg.length() == 0 || msgArg.length() > 200) {
    server.send(400, "application/json", "{\"error\":\"Message must be 1-200 chars\"}");
    return;
  }
  if (reminderCount >= MAX_REMINDERS) {
    server.send(400, "application/json", "{\"error\":\"Max 20 reminders reached\"}");
    return;
  }

  uint32_t currentTs = (uint32_t)timeClient.getEpochTime();
  if (currentTs < 1000000000UL) {
    server.send(503, "application/json", "{\"error\":\"Clock not synced yet\"}");
    return;
  }

  uint32_t eventTs = (uint32_t)tsArg.toInt();
  int32_t  offset  = (int32_t)offsetArg.toInt();

  if (offset != 0 && offset != -300 && offset != -900) {
    server.send(400, "application/json", "{\"error\":\"Offset must be 0, -300, or -900\"}");
    return;
  }
  // Allow events from now up to 8 days in future (691200 seconds)
  // Subtract 60 seconds for clock skew tolerance (event can be up to 1 min in the past)
  if (eventTs < currentTs - 60 || eventTs > currentTs + 691200UL) {
    Serial.print("Validation failed: currentTs="); Serial.print(currentTs);
    Serial.print(" eventTs="); Serial.print(eventTs);
    Serial.print(" diff="); Serial.println((int32_t)(eventTs - currentTs));
    server.send(400, "application/json", "{\"error\":\"Event must be within the next 8 days\"}");
    return;
  }

  uint32_t triggerTs = (uint32_t)((int64_t)eventTs + offset);

  // Assign unique ID (resolve collisions)
  uint32_t newId = currentTs;
  bool collision = true;
  while (collision) {
    collision = false;
    for (int i = 0; i < reminderCount; i++) {
      if (reminders[i].id == newId) { newId++; collision = true; break; }
    }
  }

  Reminder& r    = reminders[reminderCount];
  r.id           = newId;
  r.eventTimestamp   = eventTs;
  r.reminderOffset   = offset;
  r.triggerTimestamp = triggerTs;
  r.triggered        = false;
  msgArg.toCharArray(r.message, sizeof(r.message));
  reminderCount++;

  if (!saveReminders()) {
    reminderCount--;
    server.send(500, "application/json", "{\"error\":\"Storage write failed\"}");
    return;
  }

  JsonDocument doc;
  doc["id"]               = r.id;
  doc["message"]          = r.message;
  doc["eventTimestamp"]   = r.eventTimestamp;
  doc["reminderOffset"]   = r.reminderOffset;
  doc["triggerTimestamp"] = r.triggerTimestamp;
  doc["triggered"]        = r.triggered;
  String json;
  serializeJson(doc, json);
  server.send(201, "application/json", json);
}

void handleDeleteReminder() {
  if (!server.hasArg("id")) {
    server.send(400, "application/json", "{\"error\":\"Missing id\"}");
    return;
  }
  uint32_t targetId = (uint32_t)server.arg("id").toInt();
  for (int i = 0; i < reminderCount; i++) {
    if (reminders[i].id == targetId) {
      // Cancel pending print if this reminder was queued
      if (pendingReminder.hasData && pendingReminder.index == i) {
        pendingReminder = {-1, false};
      } else if (pendingReminder.hasData && pendingReminder.index > i) {
        pendingReminder.index--;
      }
      // Shift array left
      for (int j = i; j < reminderCount - 1; j++) reminders[j] = reminders[j + 1];
      reminderCount--;
      saveReminders();
      server.send(200, "application/json", "{\"ok\":true}");
      return;
    }
  }
  server.send(404, "application/json", "{\"error\":\"Reminder not found\"}");
}

// === Settings API ===

void handleGetSettings() {
  JsonDocument doc;
  doc["paperAdvanceBefore"] = deviceConfig.paperAdvanceBefore;
  doc["paperAdvanceAfter"] = deviceConfig.paperAdvanceAfter;
  String json;
  serializeJson(doc, json);
  server.send(200, "application/json", json);
}

void handlePostSettings() {
  if (server.hasArg("paperAdvanceBefore")) {
    int val = server.arg("paperAdvanceBefore").toInt();
    if (val >= 1 && val <= 5) deviceConfig.paperAdvanceBefore = val;
  }
  if (server.hasArg("paperAdvanceAfter")) {
    int val = server.arg("paperAdvanceAfter").toInt();
    if (val >= 1 && val <= 5) deviceConfig.paperAdvanceAfter = val;
  }
  saveConfig();
  server.send(200, "application/json", "{\"ok\":true}");
}

// === Reminder Execution ===

void checkAndFireReminders() {
  uint32_t currentTs = (uint32_t)timeClient.getEpochTime();
  if (currentTs < 1000000000UL) return; // NTP not synced
  if (currentReceipt.hasData)   return; // receipt printing in progress
  if (pendingReminder.hasData)  return; // reminder already queued
  for (int i = 0; i < reminderCount; i++) {
    if (!reminders[i].triggered && currentTs >= reminders[i].triggerTimestamp) {
      reminders[i].triggered = true;
      pendingReminder = {i, true};
      saveReminders(); // persist triggered=true before print
      break;
    }
  }
}

void printReminder(int index) {
  Reminder& r  = reminders[index];
  time_t rawTime = (time_t)r.eventTimestamp;
  struct tm* t   = gmtime(&rawTime);
  char timeBuf[20];
  sprintf(timeBuf, "%02d/%02d/%04d %02d:%02d",
          t->tm_mday, t->tm_mon + 1, t->tm_year + 1900,
          t->tm_hour, t->tm_min);

  ledOn();
  setUpsideDown(true);
  advancePaper(deviceConfig.paperAdvanceBefore);
  printWrappedUpsideDown(String(r.message));
  advancePaper(1);
  printCentered(String("EVENT: ") + String(timeBuf));
  setInverse(true);
  printCentered("** REMINDER **");
  setInverse(false);
  advancePaper(deviceConfig.paperAdvanceAfter);
  ledOff();
}

// === Time & Printer Functions ===
String getFormattedDateTime() {
  timeClient.update();
  time_t rawTime = timeClient.getEpochTime();
  struct tm* t = gmtime(&rawTime);
  String days[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
  String months[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};

  char buf[32];
  sprintf(buf, "%s, %02d %s %d", days[t->tm_wday].c_str(), t->tm_mday, months[t->tm_mon].c_str(), t->tm_year + 1900);
  return String(buf);
}

void initializePrinter() {
  printer.begin(9600, SERIAL_8N1, PRINTER_RX, PRINTER_TX);
  delay(1000);
  printer.write(0x1B); printer.write('@'); // Reset
  delay(100);
  printer.write(0x1B); printer.write('7'); // Heating parameters
  printer.write((uint8_t)15); printer.write((uint8_t)150); printer.write((uint8_t)250);
  printer.write(0x1B); printer.write('{'); printer.write((uint8_t)0x01); // Upside down
}

void printReceipt() {
  ledOn();
  setUpsideDown(true);
  advancePaper(deviceConfig.paperAdvanceBefore);
  printWrappedUpsideDown(currentReceipt.message);
  setInverse(true);
  printLine(currentReceipt.timestamp);
  setInverse(false);
  advancePaper(deviceConfig.paperAdvanceAfter);
  ledOff();
}

void printServerInfo() {
  setUpsideDown(true);
  advancePaper(3);
  printCentered(WiFi.localIP().toString());
  printCentered("or");
  printCentered("http://lifereceipt.local");
  printCentered("Open in your browser:");
  advancePaper(1);
  printCentered("Welcome to Life Receipt");
  advancePaper(1);
  setInverse(true);
  printCentered("CONNECTED!");
  setInverse(false);
  advancePaper(2);

  // Print QR code for mDNS address
  printQRCode();
  advancePaper(2);
}

void setUpsideDown(bool enable) {
  printer.write(0x1B); printer.write('{');
  printer.write(enable ? (uint8_t)0x01 : (uint8_t)0x00);
}

void setInverse(bool enable) {
  printer.write(0x1D); printer.write('B');
  printer.write(enable ? (uint8_t)1 : (uint8_t)0);
}

void printQRCode() {
  // Read QR code bitmap from LittleFS and print
  File qrFile = LittleFS.open("/qrcode.bmp", "r");
  if (!qrFile) {
    Serial.println("QR code file not found!");
    return;
  }

  // BMP file: 116x116 pixels, 1-bit color
  // Skip BMP header (54 bytes)
  qrFile.seek(54);

  int width = 116;  // pixels
  int height = 116; // pixels
  int bytesPerRow = (width + 7) / 8; // 15 bytes for 116 pixels
  int padding = (4 - (bytesPerRow % 4)) % 4; // BMP padding to 4-byte boundary
  int rowSize = bytesPerRow + padding;

  // Read entire bitmap into memory for processing
  int totalBytes = height * rowSize;
  byte* bitmap = (byte*)malloc(totalBytes);
  if (!bitmap) {
    Serial.println("Memory allocation failed!");
    qrFile.close();
    return;
  }

  qrFile.read(bitmap, totalBytes);
  qrFile.close();

  // ESC/POS: Print image command
  // GS v 0 (bit image, normal)
  printer.write(0x1D);  // GS
  printer.write('v');   // v
  printer.write(0x00);  // 0 - normal density

  // Width in bytes (16-bit, little-endian)
  uint16_t widthBytes = bytesPerRow;
  printer.write(widthBytes & 0xFF);
  printer.write((widthBytes >> 8) & 0xFF);

  // Height in pixels (16-bit, little-endian)
  uint16_t heightPixels = height;
  printer.write(heightPixels & 0xFF);
  printer.write((heightPixels >> 8) & 0xFF);

  // Send bitmap data (BMP is stored bottom-to-top, so reverse)
  for (int y = height - 1; y >= 0; y--) {
    int rowOffset = y * rowSize;
    for (int x = 0; x < bytesPerRow; x++) {
      printer.write(bitmap[rowOffset + x]);
    }
  }

  free(bitmap);
  delay(200);
}

void printLine(String line) {
  unsigned long t = millis();
  while (printer.availableForWrite() < (int)line.length() + 2) {
    if (millis() - t > 2000) return;
    delay(1);
  }
  printer.println(line);
}

void advancePaper(int lines) { for (int i = 0; i < lines; i++) printer.write((uint8_t)0x0A); }

void printCentered(String text) {
  int len = (int)text.length();
  if (len < maxCharsPerLine) {
    int pad = (maxCharsPerLine - len) / 2;
    for (int i = 0; i < pad; i++) text = " " + text;
  }
  printLine(text);
}

void printWrappedUpsideDown(String text) {
  String lines[50]; int count = 0;

  // Normalize line endings
  text.replace("\r\n", "\n");
  text.replace("\r", "\n");

  int start = 0;
  while (start <= (int)text.length() && count < 50) {
    int nl = text.indexOf('\n', start);
    String seg = (nl == -1) ? text.substring(start) : text.substring(start, nl);
    start = (nl == -1) ? (int)text.length() + 1 : nl + 1;

    seg.trim();
    if (seg.length() == 0) continue;

    // Word-wrap this logical line
    while (seg.length() > 0 && count < 50) {
      if ((int)seg.length() <= maxCharsPerLine) {
        lines[count++] = seg; break;
      }
      int lastSpace = seg.lastIndexOf(' ', maxCharsPerLine);
      if (lastSpace == -1) lastSpace = maxCharsPerLine;
      lines[count++] = seg.substring(0, lastSpace);
      seg = seg.substring(lastSpace); seg.trim();
    }
  }

  for (int i = count - 1; i >= 0; i--) printLine(lines[i]);
}

void updateLED() {
  if (!ledBlinking) return;
  if (millis() - ledBlinkStartTime >= ledBlinkDuration) {
    ledOff(); ledBlinking = false;
  } else if (millis() - previousToggleTime >= blinkInterval) {
    ledState = !ledState;
    digitalWrite(LED_PIN, ledState);
    previousToggleTime = millis();
  }
}

void ledOn() { digitalWrite(LED_PIN, HIGH); }
void ledOff() { digitalWrite(LED_PIN, LOW); }

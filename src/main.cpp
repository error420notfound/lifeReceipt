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
void handleGetHistory();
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
void loadHistory();
bool saveHistory();
bool pruneHistory(uint32_t now);
void appendHistory(const String& type, const String& content, uint32_t preferredId = 0);
uint32_t nextHistoryId(uint32_t preferredId = 0);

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
  String type;
  uint32_t jobId;
  bool hasData;
};
Receipt currentReceipt = {"", "", "message", 0, false};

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

// === Completed Print History ===
#define MAX_HISTORY 20
#define HISTORY_RETENTION_SECONDS 86400UL

struct HistoryEntry {
  uint32_t id;
  char type[10];
  char content[513];
  uint32_t printedAt;
};

HistoryEntry printHistory[MAX_HISTORY];
int historyCount = 0;
bool historyPrunedAfterSync = false;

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

void loadHistory() {
  historyCount = 0;
  if (!LittleFS.exists("/history.json")) {
    Serial.println("No history.json, starting empty.");
    return;
  }

  File f = LittleFS.open("/history.json", "r");
  if (!f) {
    Serial.println("Failed to open history.json for read.");
    return;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) {
    Serial.print("history.json parse error: "); Serial.println(err.c_str());
    LittleFS.remove("/history.json");
    return;
  }

  JsonArray arr = doc["history"].as<JsonArray>();
  for (JsonObject obj : arr) {
    if (historyCount >= MAX_HISTORY) break;
    String type = obj["type"] | String("");
    String content = obj["content"] | String("");
    uint32_t printedAt = obj["printedAt"] | (uint32_t)0;
    if ((type != "message" && type != "list" && type != "reminder") ||
        content.length() == 0 || printedAt == 0) {
      continue;
    }

    HistoryEntry& entry = printHistory[historyCount++];
    entry.id = obj["id"] | printedAt;
    type.toCharArray(entry.type, sizeof(entry.type));
    content.toCharArray(entry.content, sizeof(entry.content));
    entry.printedAt = printedAt;
  }

  // Keep API output deterministic even if the file was manually edited.
  for (int i = 0; i < historyCount - 1; i++) {
    for (int j = i + 1; j < historyCount; j++) {
      if (printHistory[j].printedAt > printHistory[i].printedAt) {
        HistoryEntry tmp = printHistory[i];
        printHistory[i] = printHistory[j];
        printHistory[j] = tmp;
      }
    }
  }

  Serial.print("Loaded "); Serial.print(historyCount); Serial.println(" history item(s).");
}

bool saveHistory() {
  File f = LittleFS.open("/history.json", "w");
  if (!f) {
    Serial.println("Failed to open history.json for write.");
    return false;
  }

  JsonDocument doc;
  JsonArray arr = doc["history"].to<JsonArray>();
  for (int i = 0; i < historyCount; i++) {
    JsonObject obj = arr.add<JsonObject>();
    obj["id"] = printHistory[i].id;
    obj["type"] = printHistory[i].type;
    obj["content"] = printHistory[i].content;
    obj["printedAt"] = printHistory[i].printedAt;
  }
  serializeJson(doc, f);
  f.close();
  return true;
}

bool pruneHistory(uint32_t now) {
  if (now < 1000000000UL) return false;

  int writeIndex = 0;
  bool changed = false;
  for (int i = 0; i < historyCount; i++) {
    uint32_t printedAt = printHistory[i].printedAt;
    bool expired = printedAt > now || now - printedAt > HISTORY_RETENTION_SECONDS;
    if (expired) {
      changed = true;
      continue;
    }
    if (writeIndex != i) printHistory[writeIndex] = printHistory[i];
    writeIndex++;
  }
  historyCount = writeIndex;
  return changed;
}

uint32_t nextHistoryId(uint32_t preferredId) {
  uint32_t candidate = preferredId;
  if (candidate == 0) {
    candidate = (uint32_t)timeClient.getEpochTime();
    if (candidate < 1000000000UL) candidate = (uint32_t)millis();
  }

  bool collision = true;
  while (collision) {
    collision = false;
    for (int i = 0; i < historyCount; i++) {
      if (printHistory[i].id == candidate) {
        candidate++;
        collision = true;
        break;
      }
    }
  }
  return candidate;
}

void appendHistory(const String& type, const String& content, uint32_t preferredId) {
  uint32_t now = (uint32_t)timeClient.getEpochTime();
  if (now < 1000000000UL) {
    Serial.println("History skipped: clock not synced.");
    return;
  }

  pruneHistory(now);
  int last = historyCount < MAX_HISTORY ? historyCount : MAX_HISTORY - 1;
  for (int i = last; i > 0; i--) printHistory[i] = printHistory[i - 1];

  HistoryEntry& entry = printHistory[0];
  entry.id = nextHistoryId(preferredId);
  type.toCharArray(entry.type, sizeof(entry.type));
  content.toCharArray(entry.content, sizeof(entry.content));
  entry.printedAt = now;
  if (historyCount < MAX_HISTORY) historyCount++;

  if (!saveHistory()) Serial.println("Failed to persist print history.");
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
  loadHistory();
  initializePrinter();

  // WiFiManager with custom Device Name parameter
  WiFiManager wifiManager;
  static const char portalHead[] PROGMEM = R"lifereceipt(
<style>
:root{
  color-scheme:light;
  --canvas:#f6f7f2;--surface:#fff;--surface-muted:#f2f4ef;
  --text:#1d211e;--muted:#626862;--tertiary:#929890;
  --border:rgba(29,33,30,.15);--border-strong:rgba(29,33,30,.28);
  --accent:#169447;--accent-hover:#0f7f3a;--accent-soft:#e7f5e9;
  --danger:#bb3e3e;--danger-soft:#faeceb;
  --shadow:0 12px 32px rgba(18,31,21,.08);
}
*{box-sizing:border-box}
html{min-width:320px;background:var(--canvas)}
body{
  min-width:320px;min-height:100vh;margin:0;padding:24px 16px 40px;
  background:
    radial-gradient(circle at 50% 4%,rgba(54,195,98,.10),transparent 300px),
    var(--canvas)!important;
  color:var(--text);font-family:Inter,ui-sans-serif,-apple-system,BlinkMacSystemFont,
    "Segoe UI",Roboto,Helvetica,Arial,sans-serif!important;
  font-size:16px;line-height:1.5;text-align:center;
  -webkit-font-smoothing:antialiased;text-rendering:optimizeLegibility;
}
.wrap{
  display:inline-block;width:min(100%,560px);min-width:0!important;max-width:560px!important;
  margin:0 auto;padding:26px clamp(20px,6vw,38px) 30px;
  border:1px solid var(--border);border-radius:18px;background:var(--surface);
  box-shadow:var(--shadow);text-align:left;
}
.portal-header{margin:0 0 28px}
.portal-brand{display:flex;align-items:center;gap:10px;margin-bottom:30px;color:var(--accent)}
.portal-brand svg{width:30px;height:30px;flex:0 0 auto;fill:none;stroke:currentColor;
  stroke-width:1.8;stroke-linecap:round;stroke-linejoin:round}
.portal-brand span{font-size:20px;font-weight:750;letter-spacing:-.035em}
.portal-header h1{
  margin:0;color:var(--text);font-size:clamp(34px,10vw,48px);font-weight:760;
  letter-spacing:-.055em;line-height:1.02;text-align:left;
}
.portal-header p{max-width:440px;margin:14px 0 0;color:var(--muted);font-size:17px;line-height:1.55}
.home .wrap>h1,.home .wrap>h3{display:none}
h1,h2,h3,p,label,a,button,input,select,.msg{font-family:inherit}
label{display:block;margin:18px 0 7px;color:var(--text);font-size:14px;font-weight:680}
input,select{
  width:100%;min-height:50px;margin:0!important;padding:12px 14px!important;
  border:1px solid var(--border)!important;border-radius:12px!important;outline:0;
  background:var(--surface)!important;color:var(--text)!important;
  box-shadow:0 1px 2px rgba(18,31,21,.05);
  font-size:16px!important;transition:border-color .14s ease,box-shadow .14s ease;
}
input:hover,select:hover{border-color:var(--border-strong)!important}
input:focus,select:focus{border-color:var(--accent)!important;box-shadow:0 0 0 4px var(--accent-soft)!important}
input::placeholder{color:var(--tertiary);opacity:1}
#showpass{
  display:inline-block;width:20px!important;min-height:20px;height:20px;margin:12px 8px 0 2px!important;
  padding:0!important;vertical-align:-4px;accent-color:var(--accent);box-shadow:none!important;
}
label[for=showpass]{display:inline-block;margin:10px 0 0;font-size:14px;font-weight:560;color:var(--muted)}
button,.retry-action{
  display:inline-flex;width:100%;min-height:50px;align-items:center;justify-content:center;
  margin:0;padding:12px 16px;border:1px solid transparent;border-radius:12px;
  background:var(--accent)!important;color:#fff!important;font-size:16px!important;
  font-weight:700;line-height:1.3!important;text-align:center;text-decoration:none;
  cursor:pointer;box-shadow:0 10px 24px rgba(22,148,71,.18);
  transition:background .14s ease,border-color .14s ease,box-shadow .14s ease,transform .14s ease;
}
button:hover,.retry-action:hover{background:var(--accent-hover)!important;transform:translateY(-1px)}
button:focus-visible,.retry-action:focus-visible,a:focus-visible,input:focus-visible{
  outline:2px solid var(--accent);outline-offset:3px;
}
form[action*="refresh"] button,form[action="/info"] button,form[action="/restart"] button,
form[action="/close"] button,form[action="/exit"] button,form[action="/0wifi"] button,
form[action="/param"] button,form[action="/"] button{
  border-color:var(--border)!important;background:var(--surface-muted)!important;
  color:var(--text)!important;box-shadow:none;
}
form[action*="refresh"] button:hover,form[action="/info"] button:hover,
form[action="/restart"] button:hover,form[action="/close"] button:hover,
form[action="/exit"] button:hover,form[action="/0wifi"] button:hover,
form[action="/param"] button:hover,form[action="/"] button:hover{
  border-color:var(--border-strong)!important;background:#e9ede7!important;
}
button.D{border-color:#e8b9b7!important;background:var(--danger-soft)!important;color:var(--danger)!important;box-shadow:none}
.wifi .wrap>div:not([class]){
  min-height:50px;margin:8px 0!important;padding:0 14px!important;border:1px solid var(--border);
  border-radius:12px;background:var(--surface);transition:border-color .14s ease,background .14s ease;
}
.wifi .wrap>div:not([class]):hover{border-color:var(--accent);background:var(--accent-soft)}
.wifi .wrap>div:not([class])>a{
  display:inline-flex;max-width:calc(100% - 58px);min-height:48px;align-items:center;
  overflow:hidden;color:var(--text);font-weight:650;text-decoration:none;text-overflow:ellipsis;white-space:nowrap;
}
.q{height:48px!important;min-width:38px!important;margin:0!important;padding:16px 0 0 5px!important}
.q.h{display:none!important}
hr{height:1px;margin:24px 0;border:0;background:var(--border)}
br+br{display:none}
.msg{
  width:100%;margin:20px 0 0;padding:16px 18px;border:1px solid var(--border);
  border-left:4px solid var(--tertiary);border-radius:12px;background:var(--surface-muted);
  color:var(--muted);line-height:1.5;
}
.msg.S{border-color:#b9ddc4;border-left-color:var(--accent);background:var(--accent-soft);color:#0c642f}
.msg.D{border-color:#e8b9b7;border-left-color:var(--danger);background:var(--danger-soft);color:#8e2d2d}
.msg em,.msg small{font-style:normal}
.msg small,.info dd,.info td{font-family:"SFMono-Regular",Consolas,"Liberation Mono",monospace;font-size:13px}
.retry-action{margin-top:14px;box-shadow:none}
dl{margin:18px 0}dt{margin-top:14px;font-weight:700}dd{margin:3px 0 0;color:var(--muted);overflow-wrap:anywhere}
progress{width:100%;accent-color:var(--accent)}
a{color:var(--accent);font-weight:680;text-decoration-thickness:1px;text-underline-offset:3px}
.portal-note{margin-top:24px;color:var(--tertiary);font-size:12px;text-align:center}
@media(max-width:480px){
  body{padding:12px 10px 28px}
  .wrap{padding:22px 18px 24px;border-radius:16px}
  .portal-brand{margin-bottom:26px}
  .portal-header{margin-bottom:24px}
  .portal-header p{font-size:16px}
}
@media(prefers-reduced-motion:reduce){
  *,*::before,*::after{scroll-behavior:auto!important;transition-duration:.01ms!important}
}
</style>
<script>
document.addEventListener("DOMContentLoaded",function(){
  var body=document.body;
  var heading=document.getElementById("portal-heading");
  var intro=document.getElementById("portal-intro");
  var wifiForm=document.querySelector("form[action='wifisave']");
  var message=document.querySelector(".msg");
  function copy(title,text){if(heading)heading.textContent=title;if(intro)intro.textContent=text}
  function renameLabel(id,text){
    var label=document.querySelector("label[for='"+id+"']");
    if(label)label.textContent=text;
  }
  renameLabel("s","Wi-Fi network");
  renameLabel("p","Wi-Fi password");
  renameLabel("showpass","Show password");
  renameLabel("deviceName","Device name");
  if(wifiForm){
    var submit=wifiForm.querySelector("button[type='submit']");
    if(submit)submit.textContent="Connect to Wi-Fi";
  }
  if(body.classList.contains("home")){
    copy("Connect your printer","LifeReceipt needs your local Wi-Fi to receive and print notes from your devices.");
    var start=document.querySelector("form[action='/wifi'] button");
    if(start)start.textContent="Set up Wi-Fi";
  }else if(body.classList.contains("wifi")&&wifiForm){
    copy("Connect your printer","Choose a local Wi-Fi network, enter its password, and give this printer a recognizable name.");
  }else if(body.classList.contains("wifi")&&message){
    copy("Connecting your printer","LifeReceipt is saving these details and trying to join your Wi-Fi network.");
    message.setAttribute("role","status");
    message.setAttribute("aria-live","polite");
  }else if(body.classList.contains("info")){
    copy("Printer details","Local connection and device information for this LifeReceipt printer.");
  }else if(body.classList.contains("restart")){
    copy("Restarting printer","LifeReceipt will restart in a few seconds.");
  }else if(body.classList.contains("erase")){
    copy("Reset Wi-Fi","Remove the saved network before setting up the printer again.");
  }else{
    copy("LifeReceipt setup","Manage this printer's local Wi-Fi connection.");
  }
  if(message){
    message.setAttribute("role","status");
    message.setAttribute("aria-live","polite");
    if(message.classList.contains("D")){
      copy("Connection failed","LifeReceipt could not join that network. Check the network and password, then try again.");
      if(!document.querySelector(".retry-action")){
        var retry=document.createElement("a");
        retry.className="retry-action";
        retry.href="/wifi";
        retry.textContent="Try again";
        message.insertAdjacentElement("afterend",retry);
      }
    }else if(message.classList.contains("S")&&message.textContent.indexOf("Connected")!==-1){
      copy("Printer connected","LifeReceipt is connected to your local Wi-Fi and ready to use.");
    }
  }
});
</script>
)lifereceipt";
  static const char portalHeader[] PROGMEM = R"lifereceipt(
<div class="portal-header">
  <div class="portal-brand">
    <svg viewBox="0 0 24 24" aria-hidden="true">
      <path d="M6 3h12v18l-2.4-1.6L13.2 21l-2.4-1.6L8.4 21 6 19.4V3Z"></path>
      <path d="M9 8h6M9 12h4"></path>
    </svg>
    <span>LifeReceipt</span>
  </div>
  <h1 id="portal-heading">Connect your printer</h1>
  <p id="portal-intro">LifeReceipt needs your local Wi-Fi to receive and print notes from your devices.</p>
</div>
)lifereceipt";
  static const char portalFooter[] PROGMEM =
    "<div class='portal-note'>Local setup &middot; No internet connection required</div>";

  wifiManager.setTitle("LifeReceipt Setup");
  wifiManager.setCustomHeadElement(portalHead);
  wifiManager.setCustomBodyHeader(portalHeader);
  wifiManager.setCustomBodyFooter(portalFooter);
  WiFiManagerParameter paramDeviceName("deviceName", "Device name",
                                        deviceConfig.deviceName.c_str(), 64);
  wifiManager.addParameter(&paramDeviceName);

  if (!wifiManager.autoConnect("LifeReceipt Setup")) {
    Serial.println("Failed to connect — printing message");
    setUpsideDown(true);
    advancePaper(3);
    printCentered("and follow the steps.");
    printCentered("\"LifeReceipt Setup\"");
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
    MDNS.addService("http", "tcp", 80);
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
    printCentered("\"LifeReceipt Setup\"");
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

  uint32_t currentEpoch = (uint32_t)timeClient.getEpochTime();
  if (!historyPrunedAfterSync && currentEpoch > 1000000000UL) {
    if (pruneHistory(currentEpoch)) saveHistory();
    historyPrunedAfterSync = true;
  }

  checkAndFireReminders();

  if (pendingReminder.hasData) {
    String printedMessage = String(reminders[pendingReminder.index].message);
    uint32_t historyId = reminders[pendingReminder.index].id;
    printReminder(pendingReminder.index);
    appendHistory("reminder", printedMessage, historyId);
    // Remove the triggered reminder from the array (shift left)
    for (int j = pendingReminder.index; j < reminderCount - 1; j++)
      reminders[j] = reminders[j + 1];
    reminderCount--;
    pendingReminder = {-1, false};
    saveReminders();
  }

  if (currentReceipt.hasData) {
    printReceipt();
    appendHistory(currentReceipt.type, currentReceipt.message, currentReceipt.jobId);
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
  server.on("/api/history", HTTP_GET, handleGetHistory);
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
    String message = server.arg("message");
    String type = server.hasArg("type") ? server.arg("type") : "message";
    if (message.length() == 0 || message.length() > 512) {
      server.send(400, "application/json", "{\"error\":\"Message must be 1-512 chars\"}");
      return;
    }
    if (type != "message" && type != "list") {
      server.send(400, "application/json", "{\"error\":\"Type must be message or list\"}");
      return;
    }
    if (currentReceipt.hasData) {
      server.send(409, "application/json", "{\"error\":\"Printer is busy\"}");
      return;
    }

    currentReceipt.message = message;
    currentReceipt.timestamp = getFormattedDateTime();
    currentReceipt.type = type;
    currentReceipt.jobId = nextHistoryId();
    currentReceipt.hasData = true;

    // Trigger LED blink sequence
    ledBlinkStartTime = millis();
    ledBlinking = true;

    JsonDocument doc;
    doc["ok"] = true;
    doc["jobId"] = currentReceipt.jobId;
    String json;
    serializeJson(doc, json);
    server.send(202, "application/json", json);
  } else {
    server.send(400, "application/json", "{\"error\":\"Missing message\"}");
  }
}

void handleSubmitGet() {
  if (server.hasArg("message")) {
    if (currentReceipt.hasData) {
      server.send(409, "text/plain", "Printer is busy");
      return;
    }
    currentReceipt.message = server.arg("message");
    currentReceipt.timestamp = getFormattedDateTime();
    currentReceipt.type = "message";
    currentReceipt.jobId = nextHistoryId();
    currentReceipt.hasData = true;

    ledBlinkStartTime = millis();
    ledBlinking = true;

    server.send(200, "text/plain", "Success");
  } else {
    server.send(400, "text/plain", "Error");
  }
}

void handle404() { server.send(404, "text/plain", "Not Found"); }

void handleGetHistory() {
  uint32_t now = (uint32_t)timeClient.getEpochTime();
  if (pruneHistory(now)) saveHistory();

  JsonDocument doc;
  JsonArray arr = doc["history"].to<JsonArray>();
  for (int i = 0; i < historyCount; i++) {
    JsonObject obj = arr.add<JsonObject>();
    obj["id"] = printHistory[i].id;
    obj["type"] = printHistory[i].type;
    obj["content"] = printHistory[i].content;
    obj["printedAt"] = printHistory[i].printedAt;
  }
  String json;
  serializeJson(doc, json);
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", json);
}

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
  String localIp = WiFi.localIP().toString();
  String localUrl = "http://lifereceipt.local";
  String tailscaleCommand = "sudo tailscale up --advertise-routes=" + localIp + "/32";

  doc["paperAdvanceBefore"] = deviceConfig.paperAdvanceBefore;
  doc["paperAdvanceAfter"] = deviceConfig.paperAdvanceAfter;
  doc["localIp"] = localIp;
  doc["localUrl"] = localUrl;
  doc["tailscaleCommand"] = tailscaleCommand;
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

// ================================================================
// SMART RAILWAY STATION ANNOUNCEMENT SYSTEM  v2.0
// ================================================================

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <SPI.h>
#include <MFRC522.h>


// ================================================================
// WIFI CONFIGURATION
// ================================================================

#define USE_ACCESS_POINT_MODE  true     // true = ESP makes its own WiFi

const char* AP_SSID     = "RailwayStation";
const char* AP_PASSWORD = "train1234";        

const char* STA_SSID    = "YOUR_WIFI_NAME"; 
const char* STA_PASS    = "YOUR_WIFI_PASSWORD";


// ================================================================
// PIN DEFINITIONS
// ================================================================

#define RFID_SS_PIN    D8    
#define RFID_RST_PIN   UINT8_MAX  
#define IR_SENSOR_PIN  D3    
#define LED_GREEN      D0    
#define LED_RED        D1    
#define LED_BLUE     D2    


// ================================================================
// TIMING CONFIGURATION
// ================================================================

const unsigned long IR_CONFIRM_WINDOW = 5000;   // Max wait for IR sensor after scanning from RFID
const unsigned long ARRIVING_DURATION = 25000;  // Time spent announcing the arrival
const unsigned long AT_STATION_TIME   = 20000;  // How long the train stops at the platform
const unsigned long DEPARTING_TIME    = 20000;  // Time spent announcing the departure
const unsigned long COOLDOWN_TIME     = 9000;   // Rest time before accepting the next train
const unsigned long LED_FLASH_SPEED   = 300;    // Speed of the red warning light blinking
const unsigned long SAME_TAG_LOCKOUT  = 60000;  // Prevent the exact same card from double-scanning


// ================================================================
// TRAIN DATABASE
// ================================================================

struct Train {
  const char* uid;          // RFID tag unique ID
  const char* name;         // Train name
  const char* number;       // Train number
  const char* origin;       // Coming from
  const char* destination;  // Going to
  int         platform;     // Platform number
  const char* trainClass;   // Express / Intercity / Slow
};

Train trainDatabase[] = {
  {"A3 7E 13 3A", "Udarata Menike", "1005", "Colombo Fort", "Badulla",  1, "Express"},
  {"41 6F EC 6E", "Ruhunu Kumari",  "8058", "Maradana",     "Matara",   2, "Express"}
};
// Automatically counts how many trains are in the list above
const int TRAIN_COUNT = sizeof(trainDatabase) / sizeof(trainDatabase[0]);


// ================================================================
// STATE MACHINE
// ================================================================
enum StationState {
  STATE_IDLE,          // Empty platform, waiting for a train
  STATE_TAG_READ,      // Tag scanned, waiting for sensor check
  STATE_ARRIVING,      // Train is incoming
  STATE_AT_STATION,    // Train is parked 
  STATE_DEPARTING,     // Train is start leaving
  STATE_COOLDOWN       // System resting before the next train
};

StationState currentState = STATE_IDLE;


// ================================================================
// GLOBALS (System Memory)
// ================================================================
ESP8266WebServer server(80);              // Handles the web dashboard
MFRC522 rfid(RFID_SS_PIN, RFID_RST_PIN);  // The RFID card reader

Train*  activeTrain      = nullptr;       // The train currently at the station
int     totalTrainsToday = 0;             // Total successful arrivals today
int     falseAlarmCount  = 0;             // Times the IR sensor triggered by mistake
int     unknownTagCount  = 0;             // Unregistered cards that were denied

String  announceText     = "Railway announcement system is ready.";   // System starting voice 
String  displayText      = "System Ready";                            // System shows on the screen
long    messageId        = 0;         // Triggers a new voice announcement
String  lastScannedUID   = "";        // The last card ID system identified
String  eventLog         = "";        // History of recent events, newest firsty 

bool          ledFlashState   = false;  // Is the red LED currently on or off?
unsigned long stateStartTime  = 0;      // Stopwatch for the current train phase
unsigned long lastLedFlash    = 0;      // When the LED last blinked
unsigned long lastTagTime     = 0;      // When the last card was tapped
unsigned long lastStatusPrint = 0;      // When system last updated the serial monitor


// ================================================================
// Look up a UID in the train database
// Returns pointer to the Train, or nullptr if unknown
// ================================================================

Train* findTrainByUID(String uid) {
  // Loop through every train saved in system
  for (int i = 0; i < TRAIN_COUNT; i++) {
    if (uid.equalsIgnoreCase(String(trainDatabase[i].uid))) {
      return &trainDatabase[i];  // Yes, Hand over this train's details
    }
  }
  return nullptr;  // No, this tag is a total stranger
}


// ================================================================
// Read RFID tag, then returns UID string, or "" if no tag present
// ================================================================

// Scans for a tag and returns its unique ID
String readRFIDTag() {
  // Stop immediately if no card is tapped or it can't be read
  if (!rfid.PICC_IsNewCardPresent()) return "";
  if (!rfid.PICC_ReadCardSerial())   return "";

  String uid = "";
  // Translate the raw scanner data into a clean text ID (like "A3 7E 13 3A")
  for (byte i = 0; i < rfid.uid.size; i++) {
    if (rfid.uid.uidByte[i] < 0x10) uid += "0";  // Add leading zero if needed
    uid += String(rfid.uid.uidByte[i], HEX);     // Convert numbers to HEX text
    if (i < rfid.uid.size - 1) uid += " ";       // Add a space between bytes
  }
  uid.toUpperCase();   // Standardize all letters to uppercase

  // Put the card to sleep so it doesn't spam the system with duplicate reads
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
  return uid;   // Return the final formatted ID
}


// ================================================================
// Is the IR sensor currently blocked? (LOW = object present)
// ================================================================

// Returns true if a train is currently blocking the IR sensor
bool isIRBlocked() {
  return digitalRead(IR_SENSOR_PIN) == LOW;
}


// ================================================================
// LED control
// ================================================================

// Turns the green, red, and yellow LEDs on or off all at once
void setLEDs(bool green, bool red, bool blue) {
  digitalWrite(LED_GREEN,  green  ? HIGH : LOW);
  digitalWrite(LED_RED,    red    ? HIGH : LOW);
  digitalWrite(LED_BLUE, blue ? HIGH : LOW);
}

// Blinks the red LED on and off without freezing the rest of the system
void flashRedLED() {
  if (millis() - lastLedFlash >= LED_FLASH_SPEED) {
    ledFlashState = !ledFlashState;
    digitalWrite(LED_RED, ledFlashState ? HIGH : LOW);
    lastLedFlash = millis();
  }
}


// ================================================================
// Tell the web dashboard to speak and display a new message
// ================================================================

void announce(String spoken, String display) {
  announceText = spoken;
  displayText  = display;
  messageId++;  // browser detects change, then speaks
  Serial.println("ANNOUNCE: " + spoken);
}


// ================================================================
// Add a timestamped note to the web dashboard's history log
// ================================================================

void logEvent(String entry) {
  String stamp = String(millis() / 1000) + "s";
  eventLog = "[" + stamp + "] " + entry + "\n" + eventLog;
  if (eventLog.length() > 1200) eventLog = eventLog.substring(0, 1200);  // Delete old logs so the NodeMCU doesn't crash from low memory
  Serial.println(entry);
  Serial.println(entry);
}

// ================================================================
// Move the system to its next phase and restart the stopwatch
// ================================================================
void changeState(StationState newState) {
  currentState   = newState;
  stateStartTime = millis();  // Start counting how long system have been in this new step
}

// ===========================================================================================================================
// WEB PAGE  (dashboard + text-to-speech engine + logs)
// ===========================================================================================================================

const char PAGE_HTML[] PROGMEM = R"HTMLPAGE(
<!DOCTYPE html><html><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Railway Station Announcement System</title>
<style>
 body{margin:0;font-family:system-ui,Arial,sans-serif;background:#0d1b2a;color:#e0e1dd;padding:14px}
 h1{font-size:20px;text-align:center;margin:6px 0 14px}
 .card{background:#1b263b;border-radius:12px;padding:16px;margin-bottom:12px}
 .state{font-size:22px;font-weight:700;text-align:center;padding:14px;border-radius:12px;background:#415a77}
 .msg{font-size:17px;line-height:1.5;text-align:center;margin-top:10px}
 .stats{display:flex;gap:8px}
 .stat{flex:1;background:#1b263b;border-radius:10px;padding:12px;text-align:center;margin-bottom:10px}
 .stat b{display:block;font-size:24px;color:#ffd166}
 .stat span{font-size:11px;opacity:.75}
 button{width:100%;padding:16px;font-size:17px;font-weight:700;border:0;border-radius:12px;background:#06d6a0;color:#003b36;margin-bottom:12px}
 .lbl{font-size:15px;margin-bottom:6px;font-weight:bold}
 select, input[type="range"]{width:100%;padding:10px;margin-top:6px;border-radius:8px;background:#415a77;color:#fff;border:none}
 pre{white-space:pre-wrap;font-size:13px;max-height:250px;overflow:auto;margin:0;color:#a3b1c6;line-height:1.4}
 .time-badge{color:#06d6a0;font-weight:bold}
</style></head><body>

<h1>Station Announcement System</h1>

<button id="startBtn" onclick="startSystem()">TAP TO ENABLE ANNOUNCEMENTS</button>

<!-- Current Station Status -->
<div class="card">
  <div class="state" id="stateBox">Connecting...</div>
  <div class="msg" id="msgBox">—</div>
</div>

<!-- Voice and Speed Settings -->
<div class="card">
  <div class="lbl">VOICE SETTINGS</div>
  <select id="voiceSelect"></select>
  <div class="lbl" style="margin-top:12px">SPEED: <span id="speedVal">1</span></div>
  <input type="range" id="speedSlider" min="0.5" max="1.5" step="0.05" value="0.85" oninput="document.getElementById('speedVal').textContent=this.value">
</div>

<!-- Quick Stats -->
<div class="stats">
  <div class="stat"><b id="sTrains">0</b><span>TRAINS TODAY</span></div>
  <div class="stat"><b id="sUnknown">0</b><span>UNKNOWN TAGS</span></div>
  <div class="stat"><b id="sFalse">0</b><span>REJECTED</span></div>
</div>

<!-- Live Event Log -->
<div class="card">
  <div class="lbl">LIVE EVENT LOG</div>
  <pre id="logBox" style="margin-top:12px">waiting for data...</pre>
</div>

<script>
let lastId = -1, enabled = false, voices = [];
let lastRawLog = ""; // Used to track changes in the log

// Grab the device's built-in voices and put them in the dropdown
function loadVoices() {
  voices = speechSynthesis.getVoices();
  const select = document.getElementById('voiceSelect');
  select.innerHTML = '';
  voices.forEach((v, i) => {
    const opt = document.createElement('option');
    opt.value = i;
    opt.textContent = v.name;
    // Try to pick a female voice by default if one exists
    if(v.name.includes('Zira') || v.name.includes('Female')) opt.selected = true;
    select.appendChild(opt);
  });
}
speechSynthesis.onvoiceschanged = loadVoices;

// Start the system when the user taps the big green "TAP TO ENABLE ANNOUNCEMENTS" button
function startSystem(){
  enabled = true;
  loadVoices();
  speak("Railway station announcement system activated.");
  document.getElementById('startBtn').style.display='none';
}

// Handle speaking the text out loud
function speak(text){
  if(!enabled || !('speechSynthesis' in window)) return;
  speechSynthesis.cancel();
  const u = new SpeechSynthesisUtterance(text);
  
  // Apply the exact voice and speed the user chose in the UI
  const vIndex = document.getElementById('voiceSelect').value;
  if(voices[vIndex]) u.voice = voices[vIndex];
  u.rate = parseFloat(document.getElementById('speedSlider').value);
  
  speechSynthesis.speak(u);
}

// Convert the ESP8266's simple uptime into real-world dates and times
function formatLogsWithRealTime(rawLogData) {
  if (!rawLogData) return 'No events yet.';
  
  let lines = rawLogData.split('\n').filter(l => l.trim() !== '');
  
  // Find the highest uptime in seconds to represent "Right Now"
  let maxUptime = 0;
  lines.forEach(l => {
    let match = l.match(/^\[(\d+)s\]/);
    if (match && parseInt(match[1]) > maxUptime) {
      maxUptime = parseInt(match[1]);
    }
  });

  const now = Date.now();
  
  // // Calculate exactly when each event happened according to local date and time
  let formattedHTML = lines.map(l => {
    let match = l.match(/^\[(\d+)s\]\s*(.*)/);
    if (match) {
      let eventAgeSeconds = maxUptime - parseInt(match[1]);
      let eventDate = new Date(now - (eventAgeSeconds * 1000));
      
      // Format to YYYY-MM-DD HH:MM:SS
      let dateStr = eventDate.getFullYear() + '-' + 
                    String(eventDate.getMonth()+1).padStart(2, '0') + '-' + 
                    String(eventDate.getDate()).padStart(2, '0');
      let timeStr = String(eventDate.getHours()).padStart(2, '0') + ':' + 
                    String(eventDate.getMinutes()).padStart(2, '0') + ':' + 
                    String(eventDate.getSeconds()).padStart(2, '0');
      
      return `<span class="time-badge">[${dateStr} ${timeStr}]</span> ${match[2]}`;
    }
    return l; 
  });

  return formattedHTML.join('\n');
}

// Constantly ask the ESP8266 for the latest data
async function poll(){
  try{
    const r = await fetch('/status');
    const d = await r.json();

    // Update the dashboard text
    document.getElementById('stateBox').textContent = d.state;
    document.getElementById('msgBox').textContent   = d.display;
    document.getElementById('sTrains').textContent  = d.trains;
    document.getElementById('sUnknown').textContent = d.unknown;
    document.getElementById('sFalse').textContent   = d.rejected;
    
    // Process and update the log only if new events occurred
    if (d.log !== lastRawLog) {
      document.getElementById('logBox').innerHTML = formatLogsWithRealTime(d.log);
      lastRawLog = d.log;
    }
    
    // Trigger the voice if a brand new announcement ID arrives
    if(d.id !== lastId){ 
      if(lastId !== -1) speak(d.speak);
      lastId = d.id;
    }
  }catch(e){
    document.getElementById('stateBox').textContent = 'Disconnected';
  }
}

// Check for updates every 800 milliseconds
setInterval(poll, 800);
poll();
</script></body></html>
)HTMLPAGE";


// ================================================================
// Web route handlers
// ================================================================

// Serve the main dashboard webpage
void handleRoot() {
  server.send_P(200, "text/html", PAGE_HTML);
}

// Send live system updates to the browser as JSON
void handleStatus() {
  // Turn internal system codes into readable status labels
  String stateName;
  switch (currentState) {
    case STATE_IDLE:       stateName = "🟢 PLATFORM CLEAR";     break; 
    case STATE_TAG_READ:   stateName = "🟡 TRAIN IDENTIFIED";   break;
    case STATE_ARRIVING:   stateName = "🔴 TRAIN ARRIVING";     break;
    case STATE_AT_STATION: stateName = "🔵 TRAIN AT PLATFORM";  break;
    case STATE_DEPARTING:  stateName = "🔴 TRAIN DEPARTING";    break;
    case STATE_COOLDOWN:   stateName = "🔄 RESETTING EVENT";    break;
  }

  // Pack announcements, IDs, and stats into a JSON string
  String json = "{";
  json += "\"state\":\""    + stateName + "\",";
  json += "\"display\":\""  + displayText + "\",";
  json += "\"speak\":\""    + announceText + "\",";
  json += "\"id\":"         + String(messageId) + ",";
  json += "\"trains\":"     + String(totalTrainsToday) + ",";
  json += "\"unknown\":"    + String(unknownTagCount) + ",";
  json += "\"rejected\":"   + String(falseAlarmCount) + ",";

  // Escape quotes and newlines so the log won't break JSON parsing
  String safeLog = eventLog;
  safeLog.replace("\"", "'");
  safeLog.replace("\n", "\\n");
  json += "\"log\":\""      + safeLog + "\"}";

  // Deliver the JSON payload to the connected browser
  server.send(200, "application/json", json);
}


// ================================================================
// SETUP
// ================================================================

void setup() {
  Serial.begin(115200);  // Open terminal debug link
  delay(3000);           // Wait for power to stabilize

  // Setup sensor and indicator pins
  pinMode(IR_SENSOR_PIN, INPUT);
  pinMode(LED_GREEN,  OUTPUT);
  pinMode(LED_RED,    OUTPUT);
  pinMode(LED_BLUE, OUTPUT);
  setLEDs(true, false, false);  // Start with green light (train track is clear)

  Serial.println("\n\n================================================");
  Serial.println("  SMART RAILWAY ANNOUNCEMENT SYSTEM  v2.0");
  Serial.println("================================================");

  // Start RFID card reader
  SPI.begin();
  rfid.PCD_Init();
  Serial.println("   RC522 RFID reader initialised");
  Serial.println("   Registered trains: " + String(TRAIN_COUNT));

  // Configure network connection
#if USE_ACCESS_POINT_MODE
  // Create offline local hotspot
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASSWORD);
  Serial.println("\n HOTSPOT CREATED");
  Serial.println("    WiFi name : " + String(AP_SSID));
  Serial.println("    Password  : " + String(AP_PASSWORD));
  Serial.print(  "    Open in browser: http://");
  Serial.println(WiFi.softAPIP());
#else
  // Connect to existing local router
  WiFi.mode(WIFI_STA);
  WiFi.begin(STA_SSID, STA_PASS);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) { delay(400); Serial.print("."); }
  Serial.print("\n   Open in browser: http://");
  Serial.println(WiFi.localIP());
#endif

  // Link web pages and start dashboard server
  server.on("/",       handleRoot);
  server.on("/status", handleStatus);
  server.begin();
  Serial.println("Web server started\n");

  logEvent("System started");  // Record boot timestamp
  changeState(STATE_IDLE);     // Begin monitoring loop
}


// ==========================================================================================================================
// MAIN LOOP — Handles web requests and runs the station logic
// ==========================================================================================================================

void loop() {
  server.handleClient();          // Keep the web dashboard running
  unsigned long now = millis();   // Check the current system time

  // -------------- CONTINUOUSLY CHECK FOR TRAINS (Scan for an RFID tag) --------------
  String uid = readRFIDTag();

  // If a tag is found AND the station is waiting (IDLE STATE)
  if (uid != "" && currentState == STATE_IDLE) {
    Serial.println("\nTAG SCANNED -> UID: " + uid);

    // Prevent accidental double-scans of the same train
    if (uid == lastScannedUID && (now - lastTagTime) < SAME_TAG_LOCKOUT) {
      Serial.println("Same tag too soon — ignored");
    } else {
      Train* t = findTrainByUID(uid);   // Look up the tag in database

      if (t == nullptr) {
        // Unregistered tag found! Log it and warn the station
        unknownTagCount++;
        logEvent("Unknown tag rejected: " + uid);
        announce("Warning. An unidentified vehicle has been detected at the "
                 "signal pillar. No announcement will be made.",
                 "Unknown tag — no announcement");
      } else {
        // Valid train identified, Save its info and move to the next step
        activeTrain    = t;
        lastScannedUID = uid;
        lastTagTime    = now;
        Serial.println("   MATCH: " + String(t->name) + " (" + t->number + ")");
        logEvent(String(t->name) + " identified at signal pillar");
        displayText = String("Identified: ") + t->name + " — awaiting confirmation";
        changeState(STATE_TAG_READ);
      }
    }
  }

  // -------------- THE STATE MACHINE (What is the station doing right now?) --------------
  switch (currentState) {

    // ------------------------- Case 01 ------------------------- 
    case STATE_IDLE:
      setLEDs(true, false, false);    // Waiting for a train. Platform is clear.
      
      // If the IR sensor trips but no tag was scanned, it's a false alarm (like a hand or bird)
      if (isIRBlocked()) {
        static unsigned long lastFalse = 0;
        if (now - lastFalse > 3000) {
          falseAlarmCount++;
          lastFalse = now;
          logEvent("Object detected without valid tag — IGNORED");
          Serial.println("IR triggered but no train tag -> ignored");
        }
      }
      break;

    // ------------------------- Case 02 ------------------------- 
    case STATE_TAG_READ:
      // Tag scanned, Flashing red while we wait for the IR sensor to physically confirm the train
      digitalWrite(LED_GREEN, LOW);
      flashRedLED();

      if (isIRBlocked()) {
        // Tag + IR sensor both triggered. It's a real train. Start the arrival announcement
        totalTrainsToday++;
        String spoken = String("Attention please. Train number ") +
                        activeTrain->number + ", " + activeTrain->name +
                        ", " + activeTrain->trainClass + " train from " +
                        activeTrain->origin + " to " + activeTrain->destination +
                        ", is now arriving at platform number " +
                        String(activeTrain->platform) +
                        ". Passengers are kindly requested to stand behind "
                        "the yellow safety line. Thank you.";
        String shown = String("ANNOUNCEMENT : ") + activeTrain->name + " (" +
                       activeTrain->number + ") arriving at Platform number " +
                       String(activeTrain->platform);
        announce(spoken, shown);
        logEvent(String(activeTrain->name) + " — arrival announced");
        changeState(STATE_ARRIVING);
      }
      else if (now - stateStartTime >= IR_CONFIRM_WINDOW) {
        // The train took too long to trigger the IR sensor. Cancel the announcement
        logEvent("Tag read but train never passed — cancelled");
        Serial.println("IR confirmation timeout -> announcement cancelled");
        activeTrain = nullptr;
        changeState(STATE_COOLDOWN);
      }
      break;

    // ------------------------- Case 03 ------------------------- 
    case STATE_ARRIVING:
      // Train is currently incoming to the station. Keep flashing red
      flashRedLED();                          
      digitalWrite(LED_GREEN,  LOW);
      digitalWrite(LED_BLUE, LOW);
      // Wait for the arrival duration to finish, then announce it has stopped
      if (now - stateStartTime >= ARRIVING_DURATION) {
        String spoken = String("Train ") + activeTrain->name +
                        " has now arrived at platform number " +
                        String(activeTrain->platform) +
                        ". Passengers may board safely.";
        announce(spoken, String("ANNOUNCEMENT : ") + activeTrain->name + " at Platform number " +
                         String(activeTrain->platform));
        logEvent(String(activeTrain->name) + " — arrived at platform");
        changeState(STATE_AT_STATION);
      }
      break;

    // ------------------------- Case 04 ------------------------- 
    case STATE_AT_STATION:
      // Train is parked at the platform. Steady blue light
      setLEDs(false, false, true);    
      // Wait for boarding to finish, then announce departure       
      if (now - stateStartTime >= AT_STATION_TIME) {
        String spoken = String("Train ") + activeTrain->name +
                        " to " + activeTrain->destination +
                        " is now departing from platform number " +
                        String(activeTrain->platform) +
                        ". Please do not attempt to board. "
                        "Stand clear of the platform edge.";
        announce(spoken, String("ANNOUNCEMENT : ") + activeTrain->name + " departing");
        logEvent(String(activeTrain->name) + " — departure announced");
        changeState(STATE_DEPARTING);
      }
      break;

    // ------------------------- Case 05 ------------------------- 
    case STATE_DEPARTING:
    // Train is leaving. Flash red again for aware passengers
      flashRedLED();
      digitalWrite(LED_BLUE, LOW);
      if (now - stateStartTime >= DEPARTING_TIME) {

        // Once the departure time passes, clear the platform
        if (activeTrain != nullptr) {
          announce("Platform is now clear. Have a great day!", "Platform clear — ready");
          logEvent(String(activeTrain->name) + " — event completed");
        }

        changeState(STATE_COOLDOWN);
      }
      break;

    // ------------------------- Case 06 ------------------------- 
    case STATE_COOLDOWN:
      // Brief reset period before accepting the next train scan
      setLEDs(true, false, false); 

      if (now - stateStartTime >= COOLDOWN_TIME) {
        activeTrain = nullptr;    // Clear the current train data
        changeState(STATE_IDLE);  // Go back to waiting!
      }
      break;
  }

  // -------------- STATUS UPDATES (Print station stats to the Serial Monitor every 15 seconds) --------------

  if (now - lastStatusPrint >= 15000) {
    Serial.println("\n===== STATION STATUS =====");
    Serial.println(" Trains today   : " + String(totalTrainsToday));
    Serial.println(" Unknown tags   : " + String(unknownTagCount));
    Serial.println(" Rejected (IR)  : " + String(falseAlarmCount));
    Serial.println(" Active train   : " +
      String(activeTrain ? activeTrain->name : "none"));
    Serial.println("==========================\n");
    lastStatusPrint = now;
  }

  delay(20);    // Small delay to keep the NodeMCU running smoothly
}
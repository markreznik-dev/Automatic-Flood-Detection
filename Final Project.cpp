 * Smart Basement Flood Detection & Auto-Response System (UNO R4 WiFi + IFTTT)
 * --------------------------------------------------------------------------
 * HARDWARE CONFIGURATION:
 * - LCD: Parallel (RS:12, E:11, D4:5, D5:4, D6:3, D7:2)
 * - DHT11: 3-pin Module on Digital Pin 13 (Built-in 5.1k Resistor)
 * - Water Sensor: Fork-style resistive sensor on Analog A0 (SIG), power via A1
 * - Float Switch: Pushbutton on Analog A2 (Input Pullup)
 * - Outputs: Velleman Relay(7 -> IN1), Buzzer(8), Green(9), Yellow(10), Red(6)
 */

#include <LiquidCrystal.h>
#include <DHT.h>
#include <WiFiS3.h> // Handles the on-board Wi-Fi on the UNO R4

// ==================== USER CONFIGURATION ====================
const char* SECRET_SSID = " ";         // Your home Wi-Fi name
const char* SECRET_PASS = " ";     // Your home Wi-Fi password

const char* server     = "maker.ifttt.com";
const char* eventName  = "test_alert";             // Must match your IFTTT Webhook Event Name
const char* apiKey     = "mDAGHVDRGQf7EykOk9657LDZ4LuR2IzoJkNAOzw24np";      // Your unique IFTTT Maker Key
// ============================================================

WiFiClient client;

// -------------------- PINS --------------------
const int WATER_SENSOR_PIN       = A0; 
const int WATER_SENSOR_POWER_PIN = A1; 
const int DHT_PIN                = 13;
const int FLOAT_SWITCH_PIN       = A2; 
const int RELAY_PIN              = 7;  // Connects to IN1 on Velleman Relay
const int BUZZER_PIN             = 8;
const int LED_GREEN_PIN          = 9;
const int LED_YELLOW_PIN         = 10;
const int LED_RED_PIN            = 6;

#define DHTTYPE DHT11
DHT dht(DHT_PIN, DHTTYPE);
LiquidCrystal lcd(12, 11, 5, 4, 3, 2);

// -------------------- THRESHOLDS --------------------
const int THRESHOLD_MONITOR  = 50;
const int THRESHOLD_ALARM    = 300;
const int THRESHOLD_CRITICAL = 400;

enum SystemState { DRY, MONITOR, ALARM, CRITICAL };
SystemState currentState = DRY;

bool alertSent = false;
unsigned long lastToggleMs = 0;
bool blinkPhase = false;

// Variables for tracking pump drainage progress
bool isPumpingMode = false;
int lastWaterLevel = 0;
unsigned long lastPumpCheckTime = 0;
const unsigned long PUMP_EVALUATE_INTERVAL = 5000; // Check progress every 5 seconds

// -------------------- SETUP --------------------
void setup() {
  Serial.begin(9600);
  while (!Serial) { ; } 
  dht.begin();

  pinMode(WATER_SENSOR_POWER_PIN, OUTPUT);
  digitalWrite(WATER_SENSOR_POWER_PIN, LOW); 

  pinMode(FLOAT_SWITCH_PIN, INPUT_PULLUP);
  pinMode(RELAY_PIN,        OUTPUT);
  pinMode(BUZZER_PIN,       OUTPUT);
  pinMode(LED_GREEN_PIN,    OUTPUT);
  pinMode(LED_YELLOW_PIN,   OUTPUT);
  pinMode(LED_RED_PIN,      OUTPUT);

  digitalWrite(RELAY_PIN, LOW); // Safe default configuration

  lcd.begin(16, 2);
  lcd.setCursor(0, 0); lcd.print("Connecting WiFi ");
  
  while (WiFi.begin(SECRET_SSID, SECRET_PASS) != WL_CONNECTED) {
    lcd.setCursor(0, 1); lcd.print(".               ");
    delay(500);
  }

  lcd.clear();
  lcd.setCursor(0, 0); lcd.print("Flood Monitor   ");
  lcd.setCursor(0, 1); lcd.print("System Online   ");
  delay(2000);
  lcd.clear();
}

// -------------------- READ WATER SENSOR FUNCTION --------------------
int readWaterSensor() {
  digitalWrite(WATER_SENSOR_POWER_PIN, HIGH); 
  delayMicroseconds(500);                     
  int value = analogRead(WATER_SENSOR_PIN);   
  digitalWrite(WATER_SENSOR_POWER_PIN, LOW);  
  return value;
}

// -------------------- MAIN LOOP --------------------
void loop() {
  int   waterLevel   = readWaterSensor();
  bool  floatTripped = (digitalRead(FLOAT_SWITCH_PIN) == LOW);
  float tempC        = dht.readTemperature();

  if (isnan(tempC)) tempC = 0.0;

  unsigned long currentTime = millis();

  // 1. Check if we need to start pumping
  if (floatTripped || waterLevel >= THRESHOLD_CRITICAL) {
    if (!isPumpingMode) {
      isPumpingMode = true;
      lastWaterLevel = waterLevel;
      lastPumpCheckTime = currentTime;
    }
  }

  // 2. Smart Drain Logic: Evaluate pump progress every 5 seconds
  if (isPumpingMode) {
    currentState = CRITICAL; // Force state to stay critical while pumping

    if (currentTime - lastPumpCheckTime >= PUMP_EVALUATE_INTERVAL) {
      // If the water level hasn't dropped by at least 3 points, it has stalled/emptied
      if (waterLevel >= (lastWaterLevel - 3)) {
        isPumpingMode = false; // Turn off pumping mode
        Serial.println(F("[INFO] Water level stabilized. Shutting off pump."));
      } else {
        // Water is actively dropping! Update reference point and keep going
        lastWaterLevel = waterLevel;
        lastPumpCheckTime = currentTime;
        Serial.println(F("[INFO] Pump is actively lowering water. Continuing..."));
      }
    }
  } 
  // 3. Normal threshold logic when pump isn't actively locked on
  else {
    if (waterLevel >= THRESHOLD_ALARM) {
      currentState = ALARM;
    } else if (waterLevel >= THRESHOLD_MONITOR) {
      currentState = MONITOR;
    } else {
      currentState = DRY;
    }
    alertSent = false; // Reset cloud notification lock when safe
  }

  driveOutputs(waterLevel, tempC);
  updateLCD(waterLevel, tempC);

  delay(100);
}

// -------------------- HELPERS --------------------
void driveOutputs(int waterLevel, float tempC) {
  switch (currentState) {
    case DRY:
    case MONITOR:
      digitalWrite(LED_GREEN_PIN,  HIGH);
      digitalWrite(LED_YELLOW_PIN, LOW);
      digitalWrite(LED_RED_PIN,    LOW);
      noTone(BUZZER_PIN);
      digitalWrite(RELAY_PIN, LOW); 
      break;

    case ALARM:
      digitalWrite(LED_GREEN_PIN, LOW);
      digitalWrite(LED_RED_PIN,   LOW);
      blinkBeep(LED_YELLOW_PIN, 1200, 400); 
      digitalWrite(RELAY_PIN, LOW); 
      break;

    case CRITICAL:
      digitalWrite(LED_GREEN_PIN,  LOW);
      digitalWrite(LED_YELLOW_PIN, LOW);
      blinkBeep(LED_RED_PIN, 2200, 150); 
      
      digitalWrite(RELAY_PIN, HIGH); // Engages the Velleman module
      
      if (!alertSent) {
        sendWiFiAlert(waterLevel, tempC);
        alertSent = true; 
      }
      break;
  }
}

void blinkBeep(int ledPin, int toneHz, int periodMs) {
  unsigned long now = millis();
  if (now - lastToggleMs >= (unsigned long)periodMs) {
    lastToggleMs = now;
    blinkPhase = !blinkPhase;
    digitalWrite(ledPin, blinkPhase ? HIGH : LOW);
    if (blinkPhase) tone(BUZZER_PIN, toneHz);
    else            noTone(BUZZER_PIN);
  }
}

void updateLCD(int waterLevel, float tempC) {
  lcd.setCursor(0, 0);
  lcd.print("H2O:");
  lcd.print(waterLevel);
  lcd.print("      "); 

  lcd.setCursor(0, 1);
  if (isPumpingMode) {
    lcd.print("DRAINING ");
  } else {
    switch (currentState) {
      case DRY:      lcd.print("OK       "); break;
      case MONITOR:  lcd.print("WATCH    "); break;
      case ALARM:    lcd.print("ALARM    "); break;
      case CRITICAL: lcd.print("PUMP!    "); break;
    }
  }

  lcd.print("T:");
  if (tempC == 0.0) {
    lcd.print("--");
  } else {
    lcd.print((int)tempC);
    lcd.print("C ");
  }
}

void sendWiFiAlert(int waterLevel, float tempC) {
  Serial.println(F("--- SENDING EMERGENCY FLOOD REQUEST TO IFTTT ---"));
  if (WiFi.status() != WL_CONNECTED) return;

  if (client.connect(server, 80)) {
    String jsonPayload = "{\"value1\":\"" + String(waterLevel) + "\",\"value2\":\"" + String(tempC) + "\"}";
    client.print("POST /trigger/");
    client.print(eventName);
    client.print("/with/key/");
    client.print(apiKey);
    client.println(" HTTP/1.1");
    client.print("Host: ");
    client.println(server);
    client.println("Content-Type: application/json");
    client.print("Content-Length: ");
    client.println(jsonPayload.length());
    client.println();
    client.println(jsonPayload);
    client.stop();
  }
}
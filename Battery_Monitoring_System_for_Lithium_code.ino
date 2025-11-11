#include <ESP8266WiFi.h>
#include <NTPClient.h>
#include <WiFiUdp.h>
#include <LiquidCrystal_I2C.h>
#include <TimeLib.h>
#include <TinyGPS++.h>
#include <SoftwareSerial.h>
#include <Firebase_ESP_Client.h>
#include "addons/TokenHelper.h"
#include "addons/RTDBHelper.h"
#include <DHT.h>  // Include the DHT library

#define DATABASE_URL "https://bms-2025-default-rtdb.firebaseio.com/"
#define API_KEY "AIzaSyAfiPIkkkeJyzWho0EVXyyC__shojG79wU"

FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;

bool signupOK = false;
float Lat, Lng;

// LCD Configuration
LiquidCrystal_I2C lcd(0x27, 16, 2);  // Use 0x3F if not working

// Voltage Sensor (Battery) on A0
#define Sensor A0
float R1 = 30000.0;   // 30 kΩ resistor
float R2 = 7500.0;    // 7.5 kΩ resistor
float calibrationFactor = 0.0;
const float maxVoltage = 4.2;  // battery voltage at 100% charge
const float minVoltage = 2.6;  // battery voltage at 0% charge

// WiFi Configuration
const char* ssid = "ASDF";
const char* password = "ASDF@123";

// NTP Configuration for IST (UTC+5:30)
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "in.pool.ntp.org", 19800, 60000);

// Abbreviated day names array
const char* days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};

// GPS Module Configuration
static const int GPS_RXPin = D5;  // GPS TX pin connected to D5 (GPIO14)
static const int GPS_TXPin = D6;  // GPS RX pin connected to D6 (GPIO12)
static const uint32_t GPSBaud = 9600;

TinyGPSPlus gps;
SoftwareSerial gpsSerial(GPS_RXPin, GPS_TXPin);

// DHT11 Sensor Configuration on D7
#define DHTPIN D7
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

// Pushbutton on D8
#define BUTTON_PIN D8

// Variables for button press detection
int lastButtonState = HIGH;
unsigned long pressTime = 0;
const unsigned long shortPressThreshold = 500; // milliseconds

void setup() {
  Serial.begin(115200);
  gpsSerial.begin(GPSBaud);
  
  // Initialize LCD
  lcd.begin();
  lcd.backlight();
  lcd.print("Connecting WiFi");
  
  // Setup pushbutton pin (using internal pull-up)
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  
  // Initialize DHT sensor
  dht.begin();
  
  // Connect to WiFi
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    lcd.print(".");
  }
  
  lcd.clear();
  lcd.print("WiFi Connected!");
  delay(2000);

  // Start NTP client
  timeClient.begin();
  timeClient.forceUpdate();
  setTime(timeClient.getEpochTime());

  // Firebase signup and initialization
  config.api_key = API_KEY;
  config.database_url = DATABASE_URL;

  if (Firebase.signUp(&config, &auth, "", "")) {
    Serial.println("Firebase authentication successful!");
    signupOK = true;
  } else {
    Serial.printf("Firebase signup error: %s\n", config.signer.signupError.message.c_str());
  }

  config.token_status_callback = tokenStatusCallback;
  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);
}

void loop() {
  // Process incoming GPS data (non-blocking)
  while (gpsSerial.available() > 0) {
    char c = gpsSerial.read();
    gps.encode(c);
  }
  
  // Check button state for a quick press and release
  int currentButtonState = digitalRead(BUTTON_PIN);
  bool triggerDisplay = false;
  
  // Detect falling edge (button pressed)
  if (lastButtonState == HIGH && currentButtonState == LOW) {
    pressTime = millis();
  }
  // Detect rising edge (button released)
  if (lastButtonState == LOW && currentButtonState == HIGH) {
    unsigned long pressDuration = millis() - pressTime;
    if (pressDuration < shortPressThreshold) {
      triggerDisplay = true;
      Serial.println("Button quick press detected");
    }
  }
  lastButtonState = currentButtonState;
  
  // If a quick press is detected, show voltage, temperature, and humidity for 5 seconds
  if (triggerDisplay) {
    // Read sensor values
    float voltage = readVoltage();
    float temp = dht.readTemperature();
    float humidity = dht.readHumidity();
    
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("V:" + String(voltage, 2) + "V");
    lcd.setCursor(0, 1);
    lcd.print("T:" + String(temp, 1) + "C H:" + String(humidity, 0) + "%");
    
    unsigned long startTime = millis();
    while (millis() - startTime < 5000) {
      // Continue processing GPS data during display
      while (gpsSerial.available() > 0) {
        char c = gpsSerial.read();
        gps.encode(c);
      }
      delay(100);
    }
  }
  
  // Regular display update every second for the default data
  static unsigned long lastUpdate = 0;
  if (millis() - lastUpdate >= 1000) {
    lastUpdate = millis();

    // Update NTP time
    timeClient.update();
    setTime(timeClient.getEpochTime());
    if (gps.location.isValid()) {
      Serial.print("Latitude: ");
      Serial.println(gps.location.lat(), 6);
      Serial.print("Longitude: ");
      Serial.println(gps.location.lng(), 6);
      Lat = gps.location.lat();
      Lng = gps.location.lng();
      
      // Update Firebase with GPS coordinates.
      if (Firebase.ready() && signupOK) {
        Firebase.RTDB.setFloat(&fbdo, "random/Lat", Lat);
        Firebase.RTDB.setFloat(&fbdo, "random/Lng", Lng);
      }
    } else {
      Serial.println("Waiting for GPS signal...");
    }
    // Read battery voltage and calculate SoC
    float voltage = readVoltage();
    float soc = calculateSOC(voltage);
    
    // Update Firebase with battery SoC
    if (Firebase.ready() && signupOK) {
      Firebase.RTDB.setFloat(&fbdo, "random/Soc", soc);
    }

    // Format date and time for LCD
    char dateBuffer[17];
    snprintf(dateBuffer, sizeof(dateBuffer), "%02d/%02d/%02d %s",
             day(), month(), year() % 100, days[weekday() - 1]);
    char timeBuffer[17];
    snprintf(timeBuffer, sizeof(timeBuffer), "%02d:%02d:%02d Soc:%.0f%%",
             hour(), minute(), second(), soc);

    // Display the regular data on LCD
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(dateBuffer);
    lcd.setCursor(0, 1);
    lcd.print(timeBuffer);

    // Optional: Print button status and GPS info to Serial Monitor
    Serial.print("Button status: ");
    if (digitalRead(BUTTON_PIN) == LOW)
      Serial.println("PRESSED");
    else
      Serial.println("RELEASED");
  }
}

float readVoltage() {
  int value = analogRead(Sensor);
  float vOUT = (value * 3.3) / 1024.0;
  return (vOUT * (R1 + R2) / R2) - 0.42 + calibrationFactor;
}

float calculateSOC(float voltage) {
  float soc = ((voltage - minVoltage) / (maxVoltage - minVoltage)) * 100;
  return constrain(soc, 0, 100);
}

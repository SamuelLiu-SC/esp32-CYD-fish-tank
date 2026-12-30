#define DISPLAY_CYD_2USB  false
#include "LGFX_ESP32_2432S028R_CYD.hpp"
#include <7semi_DS18B20.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <esp_sleep.h>
#include "config.h"
#include <ArduinoOTA.h>
#include "esp_freertos_hooks.h"

#define ADC_PIN 34
#define TFT_WIDTH   320
#define TFT_HEIGHT  240
#define TFT_ROTATION  3


// Counters must be volatile because they change inside an interrupt/idle context
volatile uint32_t core0_idle_ticks = 0;
volatile uint32_t core1_idle_ticks = 0;

uint32_t max_idle_clicks_per_second = 0;

const int CYD_LED = 4; 
const int CYD_LED2 = 16; 
const int CYD_LED3 = 17; 

// Buffer constraints to prevent memory fragmentation
const int MAX_BUF = 64; 
char inputBuffer[MAX_BUF];
int bufIndex = 0;


void handleNetworkClient();
void readNetworkData();
void parseCommand(char* data);


WiFiServer telnetServer(23); // Standard Telnet port
WiFiClient telnetClient;

volatile bool otaInProgress = false;

DS18B20_7semi sensor(22);      
DS18B20_7semi sensor_air(27);  

static LGFX tft;
SemaphoreHandle_t tftMutex;

LGFX_Sprite otaSprite(&tft);

TaskHandle_t HandleSensorMain = NULL;
TaskHandle_t HandleSensorAir  = NULL;
TaskHandle_t HandleLDR        = NULL;
TaskHandle_t HandleMonitor    = NULL;
TaskHandle_t HandleAviationWeather = NULL;
TaskHandle_t HandleTouch      = NULL;
TaskHandle_t HandleOTA        = NULL;
TaskHandle_t HandleTEL        = NULL;

// Global Extracted Weather Caches
String extractedAirportsTemp = "--"; 
String extractedWind         = "Loading...";
String extractedHumidity     = "Loading...";
String extractedPressure     = "Loading...";

float cacheTempMain = 10.0;
float cacheTempAir  = 20.0;
int cacheLDR        = 0;
int smoothedLDR     = 0;
const float LDR_FILTER_ALPHA = 0.15f;
bool systemSleeping = false;

// Touch & Clock Display
bool displayClockMode = false;
unsigned long lastTouchTime = 0;
const unsigned long CLOCK_DISPLAY_DURATION = 30000; // 30 seconds
bool lastDisplayMode = false; // Track previous mode to detect transitions
bool clockFaceDrawn = false; // Track if clock face has been drawn
float lastHourAngle = -1.0;   // Track previous hand angles for erasing
float lastMinuteAngle = -1.0;
float lastSecondAngle = -1.0;

// Animation state variables
int animationFrame = 0;
int pulseRadius = 2;
bool pulseGrowing = true;

unsigned long cpuSampleStart = 0;
uint32_t cpuBusyMicros = 0;
uint8_t cpuUsagePercent = 0;

const char* WEEKDAY_NAMES[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};


// Hook function for Core 0 (Must be in IRAM for speed)
bool IRAM_ATTR core0_idle_hook(void) {
    core0_idle_ticks++;
    return true; 
}

// Hook function for Core 1 (Must be in IRAM for speed)
bool IRAM_ATTR core1_idle_hook(void) {
    core1_idle_ticks++;
    return true;
}

// void setupOTA() {
//   ArduinoOTA.setHostname("ESP32-Dashboard");

//   ArduinoOTA.onStart([]() {
//     if (xSemaphoreTake(tftMutex, portMAX_DELAY) == pdTRUE) {
//       tft.fillScreen(TFT_BLACK);
//       tft.setTextSize(2);
//       tft.setCursor(20, 100);
//       tft.setTextColor(TFT_YELLOW, TFT_BLACK);
//       tft.println("OTA Update Starting...");
//       xSemaphoreGive(tftMutex);
//     }
//   });

//   ArduinoOTA.onEnd([]() {
//     if (xSemaphoreTake(tftMutex, portMAX_DELAY) == pdTRUE) {
//       tft.setCursor(20, 130);
//       tft.setTextColor(TFT_GREEN, TFT_BLACK);
//       tft.println("Update Complete!");
//       xSemaphoreGive(tftMutex);
//     }
//   });

//   ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
//     int percent = (progress * 100) / total;
//     if (xSemaphoreTake(tftMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
//       tft.fillRect(20, 160, 280, 30, TFT_BLACK);
//       tft.setCursor(20, 160);
//       tft.setTextColor(TFT_WHITE, TFT_BLACK);
//       tft.printf("Updating: %d%%", percent);
//       xSemaphoreGive(tftMutex);
//     }
//   });

//   ArduinoOTA.onError([](ota_error_t error) {
//     if (xSemaphoreTake(tftMutex, portMAX_DELAY) == pdTRUE) {
//       tft.setCursor(20, 190);
//       tft.setTextColor(TFT_RED, TFT_BLACK);
//       tft.printf("Error[%u]", error);
//       xSemaphoreGive(tftMutex);
//     }
//   });

//   ArduinoOTA.begin();
// }

void setupOTA() {
  ArduinoOTA.setHostname("ESP32-Dashboard");

  // ArduinoOTA.onStart([]() {
  //   otaInProgress = true;

  //   vTaskSuspend(HandleMonitor);


  //   // Take full control of screen
  //   if (xSemaphoreTake(tftMutex, portMAX_DELAY) == pdTRUE) {
  //     tft.fillScreen(TFT_BLACK);   // ✅ FULL CLEAR
  //     tft.setTextColor(TFT_YELLOW, TFT_BLACK);
  //     tft.setTextSize(2);
  //     tft.setCursor(20, 80);
  //     tft.println("OTA UPDATE");

  //     tft.setTextColor(TFT_WHITE, TFT_BLACK);
  //     tft.setCursor(20, 110);
  //     tft.println("Starting...");

  //     xSemaphoreGive(tftMutex);
  //   }
  // });

// ArduinoOTA.onStart([]() {
//   otaInProgress = true;

//   vTaskSuspend(HandleMonitor);
//   vTaskSuspend(HandleLDR);

//   // BLOCK other tasks from accessing display
//   xSemaphoreTake(tftMutex, portMAX_DELAY);

//   tft.fillScreen(TFT_BLACK);
//   tft.setTextColor(TFT_YELLOW, TFT_BLACK);
//   tft.setTextSize(2);
//   tft.setCursor(40, 90);
//   tft.println("FIRMWARE UPDATE");

//   tft.setCursor(40, 120);
//   tft.println("Please wait...");
// });

// ArduinoOTA.onStart([]() {
//   Serial.println("OTA START");
//   otaInProgress = true;

//   // Stop other display tasks
//   vTaskSuspend(HandleMonitor);
//   vTaskSuspend(HandleLDR);

//   // Lock TFT permanently
//   //xSemaphoreTake(tftMutex, portMAX_DELAY);

//   // ✅ Create full-screen sprite
//   otaSprite.setColorDepth(16);  // RGB565
//   otaSprite.createSprite(TFT_WIDTH, TFT_HEIGHT);

//   // Draw initial screen into buffer
//   otaSprite.fillSprite(TFT_BLACK);
//   otaSprite.setTextColor(TFT_YELLOW, TFT_BLACK);
//   otaSprite.setTextSize(2);
//   otaSprite.setCursor(60, 80);
//   otaSprite.println("FIRMWARE UPDATE");

//   otaSprite.setTextColor(TFT_WHITE, TFT_BLACK);
//   otaSprite.setCursor(60, 110);
//   otaSprite.println("Starting...");

//   // ✅ Push once to screen
//   otaSprite.pushSprite(0, 0);
// });

// ArduinoOTA.onStart([]() {

//   otaInProgress = true;

//   Serial.println("OTA STARTED");

//   // HARD STOP all tasks touching TFT
//   if (HandleMonitor) vTaskSuspend(HandleMonitor);
//   if (HandleLDR) vTaskSuspend(HandleLDR);

//   // Give system a moment to settle
//   delay(50);

//   // ✅ Direct draw (no mutex)
//   tft.fillScreen(TFT_BLACK);

//   tft.setTextColor(TFT_YELLOW, TFT_BLACK);
//   tft.setTextSize(2);
//   tft.setCursor(40, 100);
//   tft.println("OTA UPDATE");
//   delay(1000);

// if (!otaSprite.createSprite(320, 80)) {
//   Serial.println("Sprite alloc FAILED");

//   // fallback direct drawing
//   tft.fillScreen(TFT_RED);
//   return;
// }


// });


ArduinoOTA.onStart([]() {

  otaInProgress = true;

  vTaskSuspend(HandleMonitor);
  vTaskSuspend(HandleLDR);

  delay(50);

  // Create smaller buffer
  if (!otaSprite.createSprite(320, 80)) {
    Serial.println("Sprite alloc FAILED - fallback");

    tft.fillScreen(TFT_BLACK);
    tft.setCursor(40, 100);
    tft.print("OTA...");
    return;
  }

  // Draw static part
  tft.fillScreen(TFT_BLACK);

  otaSprite.fillSprite(TFT_BLACK);
  otaSprite.setTextColor(TFT_YELLOW);
  otaSprite.setTextSize(2);
  otaSprite.setCursor(40, 10);
  otaSprite.println("FIRMWARE UPDATE");

  // Push once to centered area
  otaSprite.pushSprite(0, 80);
});


  // ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
  //   int percent = (progress * 100) / total;

  //   if (xSemaphoreTake(tftMutex, portMAX_DELAY) == pdTRUE) {
  //     // ✅ clear just progress area (no flicker)
  //     tft.fillRect(20, 140, 280, 40, TFT_BLACK);

  //     tft.setCursor(20, 140);
  //     tft.setTextColor(TFT_GREEN, TFT_BLACK);
  //     tft.printf("Progress: %d%%", percent);

  //     // ✅ progress bar
  //     int barWidth = (percent * 260) / 100;
  //     tft.drawRect(20, 170, 260, 15, TFT_WHITE);
  //     tft.fillRect(20, 170, barWidth, 15, TFT_GREEN);

  //     xSemaphoreGive(tftMutex);
  //   }
  // });


//   ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {

//   static int lastPercent = -1;
//   int percent = (progress * 100) / total;

//   if (percent == lastPercent) return;  // ✅ prevents excessive redraw
//   lastPercent = percent;

//   // Only redraw changed parts
//   tft.fillRect(40, 150, 240, 30, TFT_BLACK);

//   tft.setCursor(40, 150);
//   tft.setTextColor(TFT_GREEN, TFT_BLACK);
//   tft.printf("%d%%", percent);

//   int barWidth = (percent * 240) / 100;
//   tft.drawRect(40, 180, 240, 15, TFT_WHITE);
//   tft.fillRect(40, 180, barWidth, 15, TFT_GREEN);
// });


// ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {

//   static int lastPercent = -1;
//   int percent = (progress * 100) / total;

//   if (percent == lastPercent) return;
//   lastPercent = percent;

//   // ✅ Draw into buffer ONLY
//   otaSprite.fillRect(40, 140, 240, 60, TFT_BLACK);

//   otaSprite.setCursor(40, 140);
//   otaSprite.setTextColor(TFT_GREEN, TFT_BLACK);
//   otaSprite.printf("Progress: %d%%", percent);

//   // Draw progress bar
//   otaSprite.drawRect(40, 170, 240, 15, TFT_WHITE);
//   int barWidth = (percent * 240) / 100;
//   otaSprite.fillRect(40, 170, barWidth, 15, TFT_GREEN);

// // static int frame = 0;

// // int cx = 280;
// // int cy = 40;
// // int r = 10;

// // otaSprite.fillCircle(cx, cy, r, TFT_BLACK);
// // float angle = frame * 0.3;
// // int x = cx + cos(angle) * r;
// // int y = cy + sin(angle) * r;

// // otaSprite.fillCircle(x, y, 3, TFT_CYAN);

// // frame++;


//   // // ✅ Single atomic push = NO flicker
//    otaSprite.pushSprite(0, 0);

// // for (int i = 0; i < TFT_HEIGHT; i += 20) {
// //   otaSprite.pushSprite(0, 0, 0, 0, TFT_WIDTH, i);
// // }

// });

// ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {

//   int percent = (progress * 100) / total;

//   Serial.printf("OTA: %d%%\n", percent);

//   // CLEAR REGION
//   tft.fillRect(40, 140, 240, 40, TFT_BLACK);

//   tft.setCursor(40, 140);
//   tft.setTextColor(TFT_GREEN, TFT_BLACK);
//   tft.printf("%d%%", percent);

// });

ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {

  static int lastPercent = -1;
  int percent = (progress * 100) / total;

  if (percent == lastPercent) return;
  lastPercent = percent;

  // Draw inside buffer
  otaSprite.fillRect(0, 40, 320, 40, TFT_BLACK);

  otaSprite.setCursor(40, 40);
  otaSprite.setTextColor(TFT_GREEN);
  otaSprite.printf("Progress: %d%%", percent);

  // Progress bar
  otaSprite.drawRect(40, 60, 240, 12, TFT_WHITE);
  int barWidth = (percent * 240) / 100;
  otaSprite.fillRect(40, 60, barWidth, 12, TFT_GREEN);

  // Push only this strip
  otaSprite.pushSprite(0, 80);
});


  // ArduinoOTA.onEnd([]() {
  //   if (xSemaphoreTake(tftMutex, portMAX_DELAY) == pdTRUE) {
  //     tft.fillScreen(TFT_BLACK);
  //     tft.setCursor(20, 120);
  //     tft.setTextColor(TFT_GREEN, TFT_BLACK);
  //     tft.println("Rebooting...");
  //     xSemaphoreGive(tftMutex);
  //   }



    //vTaskResume(HandleMonitor);
  // });

// ArduinoOTA.onEnd([]() {
//   tft.fillScreen(TFT_BLACK);
//   tft.setCursor(60, 120);
//   tft.setTextColor(TFT_GREEN, TFT_BLACK);
//   tft.println("Rebooting...");
// });

// ArduinoOTA.onEnd([]() {

//   otaSprite.fillSprite(TFT_BLACK);
//   otaSprite.setCursor(80, 120);
//   otaSprite.setTextColor(TFT_GREEN, TFT_BLACK);
//   otaSprite.println("Rebooting...");

//   otaSprite.pushSprite(0, 0);
// });

ArduinoOTA.onEnd([]() {

  otaSprite.fillSprite(TFT_BLACK);
  otaSprite.setCursor(60, 30);
  otaSprite.setTextColor(TFT_GREEN);
  otaSprite.print("Rebooting...");

  otaSprite.pushSprite(0, 80);
});


  // ArduinoOTA.onError([](ota_error_t error) {
  //   if (xSemaphoreTake(tftMutex, portMAX_DELAY) == pdTRUE) {
  //     tft.fillScreen(TFT_BLACK);
  //     tft.setCursor(20, 120);
  //     tft.setTextColor(TFT_RED, TFT_BLACK);
  //     tft.printf("OTA Error %u", error);
  //     xSemaphoreGive(tftMutex);
  //   }
  // });


ArduinoOTA.onError([](ota_error_t error) {

  otaSprite.fillSprite(TFT_BLACK);
  otaSprite.setCursor(60, 120);
  otaSprite.setTextColor(TFT_RED, TFT_BLACK);
  otaSprite.printf("OTA Error %u", error);

  otaSprite.pushSprite(0, 0);
});


  ArduinoOTA.begin();
}


int getLastSunday(int year, int month) {
  struct tm timeinfo;
  memset(&timeinfo, 0, sizeof(timeinfo));
  timeinfo.tm_year = year - 1900;
  timeinfo.tm_mon = month - 1;
  timeinfo.tm_mday = 31;
  mktime(&timeinfo);

  while (timeinfo.tm_mon == month - 1) {
    if (timeinfo.tm_wday == 0) return timeinfo.tm_mday;
    timeinfo.tm_mday--;
    mktime(&timeinfo);
  }
  return 1;
}

bool isBritishSummerTime(time_t utcTime) {
  struct tm utcTm;
  gmtime_r(&utcTime, &utcTm);

  int year = utcTm.tm_year + 1900;
  int month = utcTm.tm_mon + 1;
  int day = utcTm.tm_mday;
  int hour = utcTm.tm_hour;

  if (month < 3 || month > 10) return false;
  if (month > 3 && month < 10) return true;

  if (month == 3) {
    int lastSunday = getLastSunday(year, 3);
    return (day > lastSunday) || (day == lastSunday && hour >= 1);
  }

  if (month == 10) {
    int lastSunday = getLastSunday(year, 10);
    return (day < lastSunday) || (day == lastSunday && hour < 1);
  }

  return false;
}

String formatTimeHM(int hour, int minute) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%02d:%02d", hour, minute);
  return String(buf);
}

// void calculateSunMoonTimes(time_t utcTime, int &sunriseH, int &sunriseM, int &sunsetH, int &sunsetM, int &moonriseH, int &moonriseM, int &moonsetH, int &moonsetM) {
//   struct tm localTm;
//   gmtime_r(&utcTime, &localTm);

//   int doy = localTm.tm_yday + 1;
//   float lat = 51.5 * DEG_TO_RAD; // approximate UK latitude
//   float decl = 23.44 * sin((2.0 * PI / 365.0) * (doy - 81));
//   float declRad = decl * DEG_TO_RAD;

//   float ha = acos(-tan(lat) * tan(declRad));
//   float dayLength = (2.0 * ha) * 180.0 / PI / 15.0;
//   float sunrise = 12.0 - dayLength / 2.0;
//   float sunset = 12.0 + dayLength / 2.0;

//   sunriseH = (int)floor(sunrise);
//   sunriseM = (int)round((sunrise - sunriseH) * 60.0);
//   sunsetH = (int)floor(sunset);
//   sunsetM = (int)round((sunset - sunsetH) * 60.0);

//   if (sunriseM >= 60) { sunriseH++; sunriseM -= 60; }
//   if (sunsetM >= 60) { sunsetH++; sunsetM -= 60; }
//   if (sunriseH < 0) sunriseH += 24;
//   if (sunsetH >= 24) sunsetH -= 24;

//   float moonAge = fmod((float)(doy + 10), 29.53);
//   float moonrise = 18.0 + moonAge * 0.5;
//   float moonset = moonrise + 12.0;

//   if (moonrise >= 24.0) moonrise -= 24.0;
//   if (moonset >= 24.0) moonset -= 24.0;

//   moonriseH = (int)floor(moonrise);
//   moonriseM = (int)round((moonrise - moonriseH) * 60.0);
//   moonsetH = (int)floor(moonset);
//   moonsetM = (int)round((moonset - moonsetH) * 60.0);

//   if (moonriseM >= 60) { moonriseH++; moonriseM -= 60; }
//   if (moonsetM >= 60) { moonsetH++; moonsetM -= 60; }
//   if (moonriseH >= 24) moonriseH -= 24;
//   if (moonsetH >= 24) moonsetH -= 24;
// }

// #include <cmath>
// #include <ctime>

// #ifndef M_PI
// #define M_PI 3.14159265358979323846
// #endif

// const float DEG_TO_RAD = M_PI / 180.0f;
// const float RAD_TO_DEG = 180.0f / M_PI;

// void calculateSunMoonTimes(time_t utcTime, int &sunriseH, int &sunriseM, int &sunsetH, int &sunsetM, int &moonriseH, int &moonriseM, int &moonsetH, int &moonsetM) {
//   struct tm localTm;
//   gmtime_r(&utcTime, &localTm);

//   int doy = localTm.tm_yday + 1;
  
//   // 1. Corrected Sun Calculations
//   float latRad = 53.2344f * DEG_TO_RAD; // Approximate UK Latitude
  
//   // Declination angle in radians
//   float declRad = 23.44f * DEG_TO_RAD * sinf((2.0f * M_PI / 365.0f) * (doy - 81));

//   // Hour Angle calculation (ensuring acos bounds)
//   float cosHA = -tanf(latRad) * tanf(declRad);
//   if (cosHA > 1.0f) cosHA = 1.0f;   // Polar night
//   if (cosHA < -1.0f) cosHA = -1.0f; // Polar day
  
//   float ha = acosf(cosHA);
//   float dayLength = (2.0f * ha) * RAD_TO_DEG / 15.0f;
  
//   float sunrise = 12.0f - dayLength / 2.0f;
//   float sunset = 12.0f + dayLength / 2.0f;

//   // Time conversion utility lambda
//   auto floatToTime = [](float hours, int &h, int &m) {
//     if (hours < 0.0f) hours += 24.0f;
//     if (hours >= 24.0f) hours = fmodf(hours, 24.0f);
//     h = (int)floorf(hours);
//     m = (int)roundf((hours - h) * 60.0f);
//     if (m >= 60) { h++; m -= 60; }
//     if (h >= 24) { h -= 24; }
//   };

//   floatToTime(sunrise, sunriseH, sunriseM);
//   floatToTime(sunset, sunsetH, sunsetM);

//   // 2. Fixed Moon Calculations (Simplified Synodic Approximation)
//   // Base ephemeris anchor (New Moon reference: Jan 6, 2000)
//   double baseUtc = 947116800; 
//   double synodicPeriod = 29.530588853;
//   double diffDays = (double)(utcTime - baseUtc) / 86400.0;
//   double moonAge = fmod(diffDays, synodicPeriod);
//   if (moonAge < 0) moonAge += synodicPeriod;

//   // Approximate moon daily delay (~50.4 minutes per day)
//   float moonrise = 6.0f + (moonAge * 24.0f / synodicPeriod);
//   float moonset = moonrise + 12.0f;

//   floatToTime(moonrise, moonriseH, moonriseM);
//   floatToTime(moonset, moonsetH, moonsetM);
// }


void standaloneFormatTime(double hours, int &h, int &m) {
    hours = fmod(hours + 24.0, 24.0);
    h = (int)floor(hours);
    m = (int)round((hours - h) * 60.0);
    if (m >= 60) { h++; m -= 60; }
    if (h >= 24) h -= 24;
}

double rev360(double angle) {
    return angle - 360.0 * floor(angle / 360.0);
}

void computeMoon(double d, double &RA, double &Dec)
{
    double N = rev360(125.1228 - 0.0529538083 * d);
    double i = 5.1454;
    double w = rev360(318.0634 + 0.1643573223 * d);
    double a = 60.2666;
    double e = 0.054900;
    double M = rev360(115.3654 + 13.0649929509 * d);

    double E = M;
    for (int k = 0; k < 5; k++) {
        E = E - (E - RAD_TO_DEG * e * sin(E * DEG_TO_RAD) - M) /
                (1 - e * cos(E * DEG_TO_RAD));
    }

    double xv = a * (cos(E * DEG_TO_RAD) - e);
    double yv = a * (sqrt(1.0 - e * e) * sin(E * DEG_TO_RAD));

    double v = atan2(yv, xv);
    double r = sqrt(xv * xv + yv * yv);

    double lonMoon = v + w * DEG_TO_RAD;

    double xeclip = r * (cos(N * DEG_TO_RAD) * cos(lonMoon)
        - sin(N * DEG_TO_RAD) * sin(lonMoon) * cos(i * DEG_TO_RAD));

    double yeclip = r * (sin(N * DEG_TO_RAD) * cos(lonMoon)
        + cos(N * DEG_TO_RAD) * sin(lonMoon) * cos(i * DEG_TO_RAD));

    double zeclip = r * (sin(lonMoon) * sin(i * DEG_TO_RAD));

    double obl = 23.4393 * DEG_TO_RAD;

    double xeq = xeclip;
    double yeq = yeclip * cos(obl) - zeclip * sin(obl);
    double zeq = yeclip * sin(obl) + zeclip * cos(obl);

    RA  = rev360(atan2(yeq, xeq) * RAD_TO_DEG);      // degrees
    Dec = atan2(zeq, sqrt(xeq * xeq + yeq * yeq));   // radians
}


void calculateSunMoonTimes(time_t utcTime,
                           int &sunriseH, int &sunriseM,
                           int &sunsetH, int &sunsetM,
                           int &moonriseH, int &moonriseM,
                           int &moonsetH, int &moonsetM)
{
    struct tm tmUtc;
    gmtime_r(&utcTime, &tmUtc);

    int doy = tmUtc.tm_yday + 1;

    const float lat = 53.2344f;
    const float lon = -0.5386f; // Lincoln approx longitude
    const float rad = M_PI / 180.0f;

    // 1. Fractional year
    float gamma = 2.0f * M_PI / 365.0f * (doy - 1);

    // 2. Equation of time (minutes)
    float eqTime = 229.18f * (0.000075f +
                             0.001868f * cosf(gamma) -
                             0.032077f * sinf(gamma) -
                             0.014615f * cosf(2 * gamma) -
                             0.040849f * sinf(2 * gamma));

    // 3. Solar declination
    float decl = 0.006918f -
                 0.399912f * cosf(gamma) +
                 0.070257f * sinf(gamma) -
                 0.006758f * cosf(2 * gamma) +
                 0.000907f * sinf(2 * gamma) -
                 0.002697f * cosf(3 * gamma) +
                 0.00148f * sinf(3 * gamma);

    float latRad = lat * rad;

    // 4. Hour angle
    float cosHA = (cosf(90.833f * rad) /
                   (cosf(latRad) * cosf(decl)) -
                   tanf(latRad) * tanf(decl));

    if (cosHA > 1.0f) cosHA = 1.0f;
    if (cosHA < -1.0f) cosHA = -1.0f;

    float ha = acosf(cosHA);
    float haDeg = ha * 180.0f / M_PI;

    // 5. Solar noon (minutes from midnight UTC)
    float solarNoon = 720.0f - (4.0f * lon) - eqTime;

    float sunriseMin = solarNoon - (haDeg * 4.0f);
    float sunsetMin  = solarNoon + (haDeg * 4.0f);

    // auto minToTime = float mins, int &h, int &m {
    //     while (mins < 0) mins += 1440.0f;
    //     while (mins >= 1440) mins -= 1440.0f;

    //     h = (int)(mins / 60);
    //     m = (int)(mins - h * 60);

    //     if (m >= 60) { h++; m -= 60; }
    //     if (h >= 24) h -= 24;
    // };

auto minToTime = [](float mins, int &h, int &m) {
    while (mins < 0) mins += 1440.0f;
    while (mins >= 1440) mins -= 1440.0f;

    h = (int)(mins / 60);
    m = (int)(mins - h * 60);

    if (m >= 60) { h++; m -= 60; }
    if (h >= 24) h -= 24;
};

    minToTime(sunriseMin, sunriseH, sunriseM);
    minToTime(sunsetMin, sunsetH, sunsetM);

//     // --- MOON (unchanged simple model) ---
//     double baseUtc = 947116800;
//     double synodicPeriod = 29.530588853;

//     double diffDays = (double)(utcTime - baseUtc) / 86400.0;
//     double moonAge = fmod(diffDays, synodicPeriod);
//     if (moonAge < 0) moonAge += synodicPeriod;

//     float moonrise = 6.0f + (moonAge * 24.0f / synodicPeriod);
//     float moonset = moonrise + 12.0f;

//     // auto floatToTime = float hIn, int &h, int &m {
//     //     if (hIn < 0) hIn += 24;
//     //     if (hIn >= 24) hIn = fmodf(hIn, 24);

//     //     h = (int)hIn;
//     //     m = (int)((hIn - h) * 60 + 0.5f);

//     //     if (m >= 60) { h++; m -= 60; }
//     //     if (h >= 24) h -= 24;
//     // };

// auto floatToTime = [](float hIn, int &h, int &m) {
//     if (hIn < 0) hIn += 24;
//     if (hIn >= 24) hIn = fmodf(hIn, 24);

//     h = (int)hIn;
//     m = (int)((hIn - h) * 60 + 0.5f);

//     if (m >= 60) { h++; m -= 60; }
//     if (h >= 24) h -= 24;
// };

//     floatToTime(moonrise, moonriseH, moonriseM);
//     floatToTime(moonset, moonsetH, moonsetM);

    // =========================================================================
    // 2. NEW ACCURATE MOON POSITION ALGORITHM (Meeus/Schlyter Ephemeris)
    // =========================================================================
    // Calculate Julian Days since Epoch J2000.0 (January 1.5, 2000)
//     double d = (double)utcTime / 86400.0 - 10957.5;

//     // Moon's orbital elements (Mean values)
//     double N = rev360(125.1228 - 0.0529538083 * d);    // Long of ascending node
//     double i = 5.1454;                                 // Inclination to ecliptic
//     double w = rev360(318.0634 + 0.1643573223 * d);    // Argument of perigee
//     double a = 60.2666;                                // Semi-major axis (Earth radii)
//     double e = 0.054900;                               // Eccentricity
//     double M = rev360(115.3654 + 13.0649929509 * d);   // Mean anomaly

//     // Solve Kepler's Equation for the Moon (Eccentric Anomaly 'E')
//     // double E = M + e * RAD_TO_DEG * sin(M * DEG_TO_RAD) * (1.0 + e * cos(M * DEG_TO_RAD));
    
// double E = M;
// for (int i = 0; i < 5; i++) {
//     E = E - (E - RAD_TO_DEG * e * sin(E * DEG_TO_RAD) - M) /
//             (1 - e * cos(E * DEG_TO_RAD));
// }

//     // Moon coordinates in orbital plane
//     double xv = a * (cos(E * DEG_TO_RAD) - e);
//     double yv = a * (sqrt(1.0 - e * e) * sin(E * DEG_TO_RAD));
    
//     double v = rev360(atan2(yv, xv) * RAD_TO_DEG); // True anomaly
//     double r = sqrt(xv * xv + yv * yv);            // Distance

//     // Calculate Moon's Longitude in Ecliptic coordinates
//     double lonMoon = rev360(v + w);

//     // Ecliptic rectangular coordinates
//     double xeclip = r * (cos(N * DEG_TO_RAD) * cos(lonMoon * DEG_TO_RAD) - sin(N * DEG_TO_RAD) * sin(lonMoon * DEG_TO_RAD) * cos(i * DEG_TO_RAD));
//     double yeclip = r * (sin(N * DEG_TO_RAD) * cos(lonMoon * DEG_TO_RAD) + cos(N * DEG_TO_RAD) * sin(lonMoon * DEG_TO_RAD) * cos(i * DEG_TO_RAD));
//     double zeclip = r * (sin(lonMoon * DEG_TO_RAD) * sin(i * DEG_TO_RAD));

//     // Convert to Equatorial coordinates (Obliquity of Ecliptic obl = 23.4393)
//     double oblRad = 23.4393 * DEG_TO_RAD;
//     double xeq = xeclip;
//     double yeq = yeclip * cos(oblRad) - zeclip * sin(oblRad);
//     double zeq = yeclip * sin(oblRad) + zeclip * cos(oblRad);

//     // Convert to Right Ascension (RA) and Declination (Dec)
//     double RA = rev360(atan2(yeq, xeq) * RAD_TO_DEG);
//     double Dec = atan2(zeq, sqrt(xeq * xeq + yeq * yeq)); // Radians

//     // Calculate Greenwich Sidereal Time (GST)
//     //double UT = fmod((double)utcTime / 3600.0, 24.0);
//     // double GMST0 = rev360(280.46061837 + 360.98564736629 * d) / 15.0; // Hours
//     // double LST = rev360((GMST0 + lon / 15.0) * 15.0) / 15.0;          // Local Sidereal Time

// double GMST = 18.697374558 + 24.06570982441908 * d; // hours
// double LST = fmod(GMST + lon / 15.0, 24.0);
// if (LST < 0) LST += 24.0;

//     // Standard correction altitude for the Moon (+0.125 degrees accounts for 
//     // refraction, parallax, and the moon's semi-diameter disc)
//     double h0_moon = 0.125 * DEG_TO_RAD; 
    
//     double cosMoonHA = (sin(h0_moon) - sin(latRad) * sin(Dec)) / (cos(latRad) * cos(Dec));
    
//     // If the moon is always up or down today, assign safe defaults
//     if (cosMoonHA > 1.0) {       // Moon never rises today
//         moonriseH = 0; moonriseM = 0; moonsetH = 0; moonsetM = 0;
//         return;
//     } else if (cosMoonHA < -1.0) { // Moon never sets today
//         moonriseH = 23; moonriseM = 59; moonsetH = 23; moonsetM = 59;
//         return;
//     }

//     double moonHA = acos(cosMoonHA) * RAD_TO_DEG / 15.0; // Convert to hours
//     //double transitTime = (RA / 15.0) - LST + UT;         // Approximate transit
//     double transit = (RA / 15.0 - LST);
// if (transit < 0) transit += 24;
// if (transit >= 24) transit -= 24;    

//     double moonrise = transit - moonHA;
//     double moonset = transit + moonHA;
// while (moonrise < 0) moonrise += 24;
// while (moonrise >= 24) moonrise -= 24;

// while (moonset < 0) moonset += 24;
// while (moonset >= 24) moonset -= 24;

//     standaloneFormatTime(moonrise, moonriseH, moonriseM);
//     standaloneFormatTime(moonset, moonsetH, moonsetM);

double d = (double)utcTime / 86400.0 - 10957.5;

// --- Sample Moon at 3 points ---
double RA0, Dec0, RA1, Dec1, RA2, Dec2;

computeMoon(d - 1, RA0, Dec0);
computeMoon(d,     RA1, Dec1);
computeMoon(d + 1, RA2, Dec2);

// --- Sidereal time ---
double GMST = 18.697374558 + 24.06570982441908 * d;
double LST = fmod(GMST + lon / 15.0, 24.0);
if (LST < 0) LST += 24.0;

// --- Initial approximation ---
double RA = RA1;
double Dec = Dec1;

double h0 = 0.125 * DEG_TO_RAD;

double cosH = (sin(h0) - sin(latRad) * sin(Dec)) /
              (cos(latRad) * cos(Dec));

// Safety clamp
if (cosH > 1.0) cosH = 1.0;
if (cosH < -1.0) cosH = -1.0;

double H = acos(cosH) * RAD_TO_DEG / 15.0;

double transit = (RA / 15.0 - LST);
while (transit < 0) transit += 24;
while (transit >= 24) transit -= 24;

double rise = transit - H;
double set  = transit + H;

// --- ✅ ONE ITERATION REFINEMENT ---
double t = rise / 24.0;   // fraction of day

// Interpolate RA/Dec
RA = RA1 + 0.5 * t * (RA2 - RA0);
Dec = Dec1 + 0.5 * t * (Dec2 - Dec0);

// Recompute
cosH = (sin(h0) - sin(latRad) * sin(Dec)) /
       (cos(latRad) * cos(Dec));

if (cosH > 1.0) cosH = 1.0;
if (cosH < -1.0) cosH = -1.0;

H = acos(cosH) * RAD_TO_DEG / 15.0;

transit = (RA / 15.0 - LST);
while (transit < 0) transit += 24;
while (transit >= 24) transit -= 24;

double moonrise = transit - H;
double moonset  = transit + H;

// Normalize
while (moonrise < 0) moonrise += 24;
while (moonrise >= 24) moonrise -= 24;

while (moonset < 0) moonset += 24;
while (moonset >= 24) moonset -= 24;

standaloneFormatTime(moonrise, moonriseH, moonriseM);
standaloneFormatTime(moonset, moonsetH, moonsetM);

}

void TaskSensorMain(void *pvParameters);
void TaskSensorAir(void *pvParameters);
void TaskLDR(void *pvParameters);
void TaskMonitor(void *pvParameters); 
void TaskAviationWeather(void *pvParameters);
void TaskTouch(void *pvParameters);
String extractJsonValue(String json, String key);
String calculateRelativeHumidity(String tempStr, String dewpStr);
String formatTimeHM(int hour, int minute);
void calculateSunMoonTimes(time_t utcTime, int &sunriseH, int &sunriseM, int &sunsetH, int &sunsetM, int &moonriseH, int &moonriseM, int &moonsetH, int &moonsetM);
void drawSpinningRadar(int cx, int cy, int r, int frame);
void drawAnalogClock(int cx, int cy, int radius);
void drawClockHand(int cx, int cy, int length, float angle, uint16_t color, int width);
void drawClockFace(int cx, int cy, int radius);
void drawClockHands(int cx, int cy, int radius);

RTC_DATA_ATTR int deep_sleep_cnt=0;

void setup() {


  Serial.begin(115200);
  delay(1000);

  // deep sleep checking 
  pinMode(CYD_LED, OUTPUT);

  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER) {
    Serial.println("Woke up from deep sleep");

    if (analogRead(ADC_PIN) < 200 && analogRead(ADC_PIN) < 200) { // read twice to avoid false positives
      Serial.println("bright enough, skipping deep sleep");
      for (size_t i = 0; i < 2; i++)
      {
        digitalWrite(CYD_LED, LOW);
        delay(1000);
        digitalWrite(CYD_LED, HIGH);
        delay(1000);
      }      
    } else {
      Serial.println("Going back to deep sleep for 10 minutes");
      deep_sleep_cnt++;
      // pinMode(CYD_LED, OUTPUT);
      // for (size_t i = 0; i < deep_sleep_cnt; i++)
      // {
      //   digitalWrite(CYD_LED, LOW);
      //   delay(1000);
      //   digitalWrite(CYD_LED, HIGH);
      //   delay(1000);
      // }
      
      esp_sleep_enable_timer_wakeup(10 * 1000000); // 1 minute
      esp_deep_sleep_start();
    }

  } else {
    Serial.println("Normal boot");
      for (size_t i = 0; i < 1; i++)
      {
        digitalWrite(CYD_LED, LOW);
        delay(1000);
        digitalWrite(CYD_LED, HIGH);
        delay(1000);
      }    
  }



    // 1. Register the idle hooks to the respective ESP32 cores
    esp_register_freertos_idle_hook_for_cpu(core0_idle_hook, 0);
    esp_register_freertos_idle_hook_for_cpu(core1_idle_hook, 1);

    Serial.println("Calibrating maximum idle capacity for 1 second...");
    delay(1000); // Let the system settle with minimal task activity

    // 2. Set baseline calibration based on your current CPU frequency (e.g., 240MHz)
    max_idle_clicks_per_second = max(core0_idle_ticks, core1_idle_ticks);
    
    core0_idle_ticks = 0;
    core1_idle_ticks = 0;
    Serial.println("Calibration complete. Monitoring started.");


  if (!sensor.begin()) Serial.println("Sensor 1 Not Found!");
  if (!sensor_air.begin()) Serial.println("Sensor Air Not Found!");

  tft.init();                             
  tft.initDMA();                          
  tft.setRotation(TFT_ROTATION);          
  tft.fillScreen(TFT_BLACK);              
  tft.setBrightness(255);                 

  pinMode(ADC_PIN, INPUT);
  analogReadResolution(12);

  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setCursor(15, 120);
  tft.setTextSize(2);
  tft.print("Connecting to WiFi...");

  WiFi.begin(ssid, password);
  int retryCounter = 0;
  while (WiFi.status() != WL_CONNECTED && retryCounter < 20) {
    delay(500);
    retryCounter++;
  }
  
  if (WiFi.status() != WL_CONNECTED) {
    tft.setCursor(15, 140);
    tft.print("WiFi FAILED");
  }

  // Sync time with NTP server after WiFi connects
  if (WiFi.status() == WL_CONNECTED) {
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    time_t now = time(nullptr);
    while (now < 24 * 3600 * 2) {
      delay(100);
      now = time(nullptr);
    }
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    setupOTA();
  }

  telnetServer.begin();
  telnetServer.setNoDelay(true);

  drawDashboardStaticLayout();

  tftMutex = xSemaphoreCreateMutex();
  if (tftMutex != NULL) {
    xTaskCreatePinnedToCore(TaskSensorMain,      "SensorMain",   3072, NULL, 2, &HandleSensorMain,        1);
    xTaskCreatePinnedToCore(TaskSensorAir,       "SensorAir",    3072, NULL, 2, &HandleSensorAir,         1);
    xTaskCreatePinnedToCore(TaskLDR,             "LDRTask",      2048, NULL, 1, &HandleLDR,               1);
    xTaskCreatePinnedToCore(TaskMonitor,         "Monitor",      4096, NULL, 1, &HandleMonitor,           0);
    xTaskCreatePinnedToCore(TaskAviationWeather, "AviationTask", 6144, NULL, 1, &HandleAviationWeather,   1);
    xTaskCreatePinnedToCore(TaskTouch,           "TouchTask",    3072, NULL, 1, &HandleTouch,             0);
    xTaskCreatePinnedToCore(TaskOTA,             "OTA",          4096, NULL, 1, &HandleOTA,               0);
    xTaskCreatePinnedToCore(TaskTEL,             "TEL",          4096, NULL, 1, &HandleTEL,               0);
  }
}

void loop() {
  vTaskDelete(NULL); 
}


// 1. Maintain the network connection
void handleNetworkClient() {
  if (telnetServer.hasClient()) {
    if (!telnetClient || !telnetClient.connected()) {
      if (telnetClient) telnetClient.stop();
      telnetClient = telnetServer.available();
      telnetClient.println("SYSTEM: Connected. Send 'LED=1' or 'TOGGLE'.");
      bufIndex = 0; // Clear buffer for new connection
    } else {
      telnetServer.available().stop();
    }
  }
}

// 2. Read incoming characters stream-by-stream
void readNetworkData() {
  while (telnetClient && telnetClient.available() > 0) {
    char c = telnetClient.read();

    // Look for Newline (\n) or Carriage Return (\r) as the end of a command
    if (c == '\n' || c == '\r') {
      if (bufIndex > 0) {
        inputBuffer[bufIndex] = '\0'; // Null-terminate the string
        parseCommand(inputBuffer);    // Execute processing
        bufIndex = 0;                 // Reset buffer index
      }
    } 
    // Handle backspaces sent from active Telnet terminals
    else if ((c == 8 || c == 127) && bufIndex > 0) {
      bufIndex--;
    } 
    // Buffer overflow guard
    else if (bufIndex < MAX_BUF - 1) {
      inputBuffer[bufIndex++] = c;
    }
  }
}

// 3. Tokenize and Route the String Matrix
void parseCommand(char* data) {
  // Extract key (everything before the '=' symbol)
  char* key = strtok(data, "=");
  // Extract value (everything after the '=' symbol)
  char* val = strtok(NULL, "=");

  if (key == NULL) return;

  // Rule A: Handle Key/Value pair (e.g., "LED=1")
  if (val != NULL) {
    if (strcmp(key, "LED") == 0) {
      int state = atoi(val);
      pinMode(CYD_LED, OUTPUT);
      digitalWrite(CYD_LED, state);
      telnetClient.printf("SUCCESS: LED set to %d\n", state);
    } 
    else if (strcmp(key, "LED2") == 0) {
      int state = atoi(val);
      pinMode(CYD_LED2, OUTPUT);
      digitalWrite(CYD_LED2, state);
      telnetClient.printf("SUCCESS: LED2 set to %d\n", state);
    }
    else if (strcmp(key, "LED3") == 0) {
      int state = atoi(val);
      pinMode(CYD_LED3, OUTPUT);
      digitalWrite(CYD_LED3, state);
      telnetClient.printf("SUCCESS: LED3 set to %d\n", state);
    }
    else {
      telnetClient.printf("ERROR: Unknown Key '%s'\n", key);
    }
  } 
  // Rule B: Handle Single Trigger Words (e.g., "TOGGLE")
  else {
    if (strcmp(key, "TOGGLE") == 0) {
      pinMode(CYD_LED, OUTPUT);
      digitalWrite(CYD_LED, !digitalRead(CYD_LED));
      telnetClient.println("SUCCESS: Toggled Builtin LED");
    } else if (strcmp(key, "TOGGLE2") == 0) {
      pinMode(CYD_LED2, OUTPUT);
      digitalWrite(CYD_LED2, !digitalRead(CYD_LED2));
      telnetClient.println("SUCCESS: Toggled LED2");
    } else if (strcmp(key, "TOGGLE3") == 0) {
      pinMode(CYD_LED3, OUTPUT);
      digitalWrite(CYD_LED3, !digitalRead(CYD_LED3));
      telnetClient.println("SUCCESS: Toggled LED3");
    } else {
      telnetClient.printf("ERROR: Unknown Trigger '%s'\n", key);
    }
  }
}

        float core0_load;
        float core1_load;


void TaskTEL(void *pvParameters) {
  int cnt=0;

  for(;;) {

    if (telnetServer.hasClient()) {
      if (!telnetClient || !telnetClient.connected()) {
        if (telnetClient) telnetClient.stop();
        telnetClient = telnetServer.available();
        telnetClient.println("--- Connected to OTA Network Monitor ---");
      } else {
        telnetServer.available().stop(); // Reject extra clients
      }
    }

    // Stream data to both physical Serial and Net Monitor
    if(1){
    //if (telnetClient && telnetClient.connected()) {
      //telnetClient.println("Hello from OTA Client!");
      cnt++;
      if (cnt % 100 == 0) {
        // telnetClient.printf("CPU Usage: %d%%\n", cpuUsagePercent);  
        // Snapshot the ticks atomically
        uint32_t c0_ticks = core0_idle_ticks;
        uint32_t c1_ticks = core1_idle_ticks;

        // Reset counters for the next interval
        core0_idle_ticks = 0;
        core1_idle_ticks = 0;

        // Calculate percent time spent in IDLE task
        float c0_idle_pct = ((float)c0_ticks / max_idle_clicks_per_second) * 100.0f;
        float c1_idle_pct = ((float)c1_ticks / max_idle_clicks_per_second) * 100.0f;

        // Constrain values between 0 and 100
        core0_load = constrain(100.0f - c0_idle_pct, 0.0f, 100.0f);
        core1_load = constrain(100.0f - c1_idle_pct, 0.0f, 100.0f);

        // Print to Serial Monitor / Serial Plotter
        //Serial.print("Core0_Load_Pct:"); Serial.print(core0_load, 1); Serial.print(" ");
        //Serial.print("Core1_Load_Pct:"); Serial.println(core1_load, 1);     
        if (telnetClient && telnetClient.connected()) {   
        telnetClient.print("Core0_Load_Pct:"); telnetClient.print(core0_load, 1); telnetClient.print(" ");
        telnetClient.print("Core1_Load_Pct:"); telnetClient.println(core1_load, 1);}
      }
    }
    //Serial.println("Hello from Hardware Serial!");

    handleNetworkClient();
    readNetworkData();

    vTaskDelay(pdMS_TO_TICKS(10));  // small, responsive
  }
}

void TaskOTA(void *pvParameters) {
  for (;;) {
    ArduinoOTA.handle();
  
    vTaskDelay(pdMS_TO_TICKS(10));  // small, responsive
  }
}


// --- TASK 1: AIR TEMPERATURE SENSOR ---
void TaskSensorAir(void *pvParameters) {
  // FIXED: Explicitly specified 8-byte array buffer to solve compile error
  uint8_t addr_air[8]; 
  for (;;) {
    if (sensor_air.getAddress(0, addr_air)) { 
      cacheTempAir = sensor_air.readTemperature(addr_air); 
    }
    vTaskDelay(pdMS_TO_TICKS(1200));
  }
}

// --- TASK 2: MAIN TEMPERATURE SENSOR ---
void TaskSensorMain(void *pvParameters) {
  // FIXED: Explicitly specified 8-byte array buffer to solve compile error
  uint8_t addr[8]; 
  for (;;) {
    if (sensor.getAddress(0, addr)) { 
      cacheTempMain = sensor.readTemperature(addr); 
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

// --- ANIMATION HELPER: SPINNING RGB BALL ---
void drawSpinningRGBBall(int cx, int cy, int radius, int frame) {
  int hue = (frame * 30) % 360;
  int r = (int)(127 + 127 * sin((hue + 0) * DEG_TO_RAD));
  int g = (int)(127 + 127 * sin((hue + 120) * DEG_TO_RAD));
  int b = (int)(127 + 127 * sin((hue + 240) * DEG_TO_RAD));

  uint16_t color = tft.color565(r, g, b);
  float angle = (frame * 30.0f) * DEG_TO_RAD;
  int highlightX = cx + (int)((radius - 4) * cos(angle));
  int highlightY = cy + (int)((radius - 4) * sin(angle));

  tft.fillCircle(cx, cy, radius + 1, TFT_BLACK);
  tft.fillCircle(cx, cy, radius, color);
  tft.fillCircle(highlightX, highlightY, radius / 4, TFT_WHITE);
  tft.drawCircle(cx, cy, radius, TFT_DARKGREY);
}

void drawSpinningRadar(int cx, int cy, int r, int frame) {
  tft.fillCircle(cx, cy, r, TFT_BLACK);
  tft.drawCircle(cx, cy, r, TFT_DARKGRAY);

  float angle1 = (frame * 45.0) * DEG_TO_RAD;
  float angle2 = ((frame * 45.0) + 90.0) * DEG_TO_RAD;

  int x1 = cx + (cos(angle1) * r);
  int y1 = cy + (sin(angle1) * r);
  int x2 = cx - (cos(angle1) * r);
  int y2 = cy - (sin(angle1) * r);

  int x3 = cx + (cos(angle2) * r);
  int y3 = cy + (sin(angle2) * r);
  int x4 = cx - (cos(angle2) * r);
  int y4 = cy - (sin(angle2) * r);

  tft.drawLine(x1, y1, x2, y2, TFT_SKYBLUE);
  tft.drawLine(x3, y3, x4, y4, TFT_SKYBLUE);
}

String calculateRelativeHumidity(String tempStr, String dewpStr) {
  if (tempStr == "--" || dewpStr == "--") return "-- %";
  float T = tempStr.toFloat();
  float Td = dewpStr.toFloat();
  float rH = 100.0 * exp((17.625 * Td) / (243.04 + Td)) / exp((17.625 * T) / (243.04 + T));
  if (rH > 100.0) rH = 100.0;
  if (rH < 0.0) rH = 0.0;
  return String((int)rH) + " %";
}

String extractJsonValue(String json, String key) {
  String searchStr = "\"" + key + "\":";
  int startIdx = json.indexOf(searchStr);
  if (startIdx == -1) return "--";
  startIdx += searchStr.length();
  if (json.charAt(startIdx) == '"') {
    startIdx++;
    int endIdx = json.indexOf('"', startIdx);
    return json.substring(startIdx, endIdx);
  } else {
    int endIdxCom = json.indexOf(',', startIdx);
    int endIdxObj = json.indexOf('}', startIdx);
    int endIdx = (endIdxCom < endIdxObj && endIdxCom != -1) ? endIdxCom : endIdxObj;
    return json.substring(startIdx, endIdx);
  }
}

void TaskAviationWeather(void *pvParameters) {
  for (;;) {

    if (WiFi.status() != WL_CONNECTED) {
      WiFi.reconnect();
    }
    
    if (WiFi.status() == WL_CONNECTED) {
      HTTPClient http;
      http.begin(metarUrl); 
      http.setUserAgent("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
      unsigned long start = millis();
      int httpCode = http.GET();
      unsigned long latency = millis() - start;
      //Serial.println("Sensor 1 Not Found!");
      Serial.print("Ping: ");
      Serial.print(latency);
      Serial.println(" ms");
      if (httpCode == HTTP_CODE_OK) {
        String jsonPayload = http.getString();
        String tempVal = extractJsonValue(jsonPayload, "temp");
        String dewpVal = extractJsonValue(jsonPayload, "dewp");
        extractedAirportsTemp = (tempVal != "--") ? tempVal : "--";
        extractedHumidity = calculateRelativeHumidity(tempVal, dewpVal);
        String wdir = extractJsonValue(jsonPayload, "wdir");
        String wspd = extractJsonValue(jsonPayload, "wspd");
        if (wdir != "--" && wspd != "--") {
          extractedWind = wdir + "o at " + wspd + " kt";
        } else {
          extractedWind = "Calm";
        }
        String altim = extractJsonValue(jsonPayload, "altim");
        if (altim != "--") {
          extractedPressure = altim + " inHg";
        } else {
          extractedPressure = "--";
        }
      } else {
        extractedWind = "Err: HTTP " + String(httpCode);
      }
      http.end();
    }
    vTaskDelay(pdMS_TO_TICKS(300000)); 
  }
}

// void drawDashboardStaticLayout() {
//   tft.fillScreen(TFT_BLACK);
//   tft.drawFastHLine(0, 25, 320, TFT_DARKGRAY);
//   tft.drawFastVLine(105, 35, 75, TFT_DARKGRAY);
//   tft.drawFastVLine(210, 35, 75, TFT_DARKGRAY);
//   tft.drawFastHLine(0, 120, 320, TFT_DARKGRAY);

//   tft.setTextSize(1);
//   tft.setTextColor(TFT_LIGHTGRAY, TFT_BLACK);
//   tft.setCursor(10, 40);  tft.print("LOCAL AIR");
//   tft.setCursor(115, 40); tft.print("MAIN PROBE");
//   tft.setCursor(220, 40); tft.print("EGXW METAR");
// }

void drawDashboardStaticLayout() {
  tft.fillScreen(TFT_BLACK);
  tft.drawFastHLine(0, 25, 320, TFT_DARKGRAY);
  tft.drawFastVLine(105, 35, 75, TFT_DARKGRAY);
  tft.drawFastVLine(210, 35, 75, TFT_DARKGRAY);
  tft.drawFastHLine(0, 120, 320, TFT_DARKGRAY);

  tft.setTextSize(1);
  tft.setTextColor(TFT_LIGHTGRAY, TFT_BLACK);
  tft.setCursor(10, 40);
  tft.print("LOCAL AIR");
  tft.setCursor(115, 40);
  tft.print("MAIN PROBE");
  tft.setCursor(220, 40);
  tft.print("EGXW METAR");

  // --- ADD THIS BLOCK FOR IP ADDRESS AT THE BOTTOM ---
  tft.setCursor(10, 226); 
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK); // Subtle grey, or use TFT_CYAN / TFT_WHITE
  if (WiFi.status() == WL_CONNECTED) {
    tft.print("IP: " + WiFi.localIP().toString());
  } else {
    tft.print("IP: Disconnected");
  }
}


void drawMatrixTransition(int columns, int rows, int speed) {
  tft.fillScreen(TFT_BLACK);
  tft.setTextSize(1);
  const char glyphs[] = "01ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  const int charW = 6;
  const int charH = 8;

  for (int col = 0; col < columns; col++) {
    int x = col * charW;
    if (x >= TFT_WIDTH) continue;

    int startY = random(0, rows);
    int length = random(10, 24);
    for (int i = 0; i < length; i++) {
      int y = (startY + i) % rows;
      if (y * charH >= TFT_HEIGHT) continue;
      char ch = glyphs[random(0, strlen(glyphs))];
      tft.setTextColor((i == 0) ? TFT_GREEN : TFT_DARKGREEN, TFT_BLACK);
      tft.setCursor(x, y * charH);
      tft.print(ch);
    }
    vTaskDelay(pdMS_TO_TICKS(speed));
  }

  vTaskDelay(pdMS_TO_TICKS(1000));
}

void drawClockTaskStats() {
  tft.setTextColor(TFT_CYAN, TFT_BLACK);
  tft.setTextSize(1);
  tft.setCursor(8, 8);
  tft.print("RTOS TASKS");

  tft.setTextSize(2);
  int y = 18;
  tft.setCursor(8, y);
  tft.printf("Main:%u", (HandleSensorMain != NULL) ? uxTaskGetStackHighWaterMark(HandleSensorMain) : 0);
  y += 18;
  tft.setCursor(8, y);
  tft.printf("Air:%u", (HandleSensorAir != NULL) ? uxTaskGetStackHighWaterMark(HandleSensorAir) : 0);
  y += 18;
  tft.setCursor(8, y);
  tft.printf("LDR:%u", (HandleLDR != NULL) ? uxTaskGetStackHighWaterMark(HandleLDR) : 0);
  y += 18;
  tft.setCursor(8, y);
  tft.printf("Mon:%u", (HandleMonitor != NULL) ? uxTaskGetStackHighWaterMark(HandleMonitor) : 0);
  y += 18;
  tft.setCursor(8, y);
  tft.printf("Av:%u", (HandleAviationWeather != NULL) ? uxTaskGetStackHighWaterMark(HandleAviationWeather) : 0);
  y += 18;
  tft.setCursor(8, y);
  tft.printf("Touch:%u", (HandleTouch != NULL) ? uxTaskGetStackHighWaterMark(HandleTouch) : 0);
  y += 18;
  tft.setCursor(8, y);
  tft.printf("OTA:%u", (HandleOTA != NULL) ? uxTaskGetStackHighWaterMark(HandleOTA) : 0);

  y += 18;
  tft.setTextSize(1);
  tft.setCursor(8, y);
  tft.printf("CPU: %.2f, %.2f", core0_load, core1_load);

  int sunriseH, sunriseM, sunsetH, sunsetM, moonriseH, moonriseM, moonsetH, moonsetM;
  time_t now = time(nullptr);
  time_t displayTime = now + (isBritishSummerTime(now) ? 3600 : 0);
  calculateSunMoonTimes(displayTime, sunriseH, sunriseM, sunsetH, sunsetM, moonriseH, moonriseM, moonsetH, moonsetM);

  y += 18;
  tft.setTextSize(2);
  tft.setCursor(8, y);
  tft.printf("SunR:%s", formatTimeHM(sunriseH+(isBritishSummerTime(now) ? 1 : 0), sunriseM).c_str());
  y += 18;
  tft.setCursor(8, y);
  tft.printf("SunS: %s", formatTimeHM(sunsetH+(isBritishSummerTime(now) ? 1 : 0), sunsetM).c_str());
  y += 18;
  tft.setCursor(8, y);
  tft.printf("MoonR: %s", formatTimeHM(moonriseH, moonriseM).c_str());
  y += 18;
  tft.setCursor(8, y);
  tft.printf("MoonS: %s", formatTimeHM(moonsetH, moonsetM).c_str());
}

// --- TASK 5: MASTER REFRESH MONITOR & ANIMATION TICKER ---
void TaskMonitor(void *pvParameters) {
  for (;;) {
    unsigned long loopStart = micros();



  if (otaInProgress) {
    vTaskDelay(pdMS_TO_TICKS(200));
    continue;
  }


    // Detect mode change and clear screen on transition
    if (displayClockMode != lastDisplayMode) {
      if (xSemaphoreTake(tftMutex, portMAX_DELAY) == pdTRUE) {
        if (displayClockMode) {
          drawMatrixTransition(TFT_WIDTH / 6, TFT_HEIGHT / 8, 28);
          tft.fillScreen(TFT_BLACK);
        } else {
          drawMatrixTransition(TFT_WIDTH / 6, TFT_HEIGHT / 8, 28);
          drawDashboardStaticLayout();
        }
        clockFaceDrawn = false; // Reset clock face flag on mode change
        xSemaphoreGive(tftMutex);
      }
      lastDisplayMode = displayClockMode;
    }
    
    if (xSemaphoreTake(tftMutex, portMAX_DELAY) == pdTRUE) {
      
      // Display analog clock if touch was detected
      if (displayClockMode) {
        time_t now = time(nullptr);
        time_t displayTime = now + (isBritishSummerTime(now) ? 3600 : 0);
        struct tm clockTime;
        gmtime_r(&displayTime, &clockTime);

        tft.setTextColor(TFT_WHITE, TFT_BLACK);
        tft.setTextSize(2);
        tft.setCursor(175, 20);
        tft.printf("%02d:%02d:%02d", clockTime.tm_hour, clockTime.tm_min, clockTime.tm_sec);

        // Draw static clock face only once
        if (!clockFaceDrawn) {
          drawClockFace(225, 145, 80);
          clockFaceDrawn = true;
          lastHourAngle = -1.0;   // Reset angles when face is redrawn
          lastMinuteAngle = -1.0;
          lastSecondAngle = -1.0;
        }
        // Draw hands every update (they change)
        drawClockHands(225, 145, 80);
        drawClockTaskStats();
        xSemaphoreGive(tftMutex);
        vTaskDelay(pdMS_TO_TICKS(500)); // Update clock every 500ms for smoother appearance
        continue;
      }
      
      // Normal dashboard display
      time_t now = time(nullptr);
      time_t displayTime = now + (isBritishSummerTime(now) ? 3600 : 0);
      struct tm localDate;
      gmtime_r(&displayTime, &localDate);
      tft.setTextColor(TFT_GREENYELLOW, TFT_BLACK);
      tft.setTextSize(2);
      tft.setCursor(5, 5);
      tft.printf("%s %02d/%02d/%04d %02d:%02d:%02d", WEEKDAY_NAMES[localDate.tm_wday], localDate.tm_mday, localDate.tm_mon + 1, localDate.tm_year + 1900, localDate.tm_hour, localDate.tm_min, localDate.tm_sec);

      // ANIMATION 1: Pulse a tiny Wi-Fi activity dot in the upper right corner (X=305, Y=13)
      tft.fillCircle(305, 13, 5, TFT_BLACK); 
      uint16_t pulseColor = (WiFi.status() == WL_CONNECTED) ? TFT_GREEN : TFT_RED;
      tft.fillCircle(305, 13, pulseRadius, pulseColor);

      if (pulseGrowing) {
        pulseRadius++;
        if (pulseRadius >= 4) pulseGrowing = false;
      } else {
        pulseRadius--;
        if (pulseRadius <= 1) pulseGrowing = true;
      }

      // 2. MIDDLE HORIZONTAL GRID ROW PROFILE
      tft.setTextColor(TFT_ORANGE, TFT_BLACK);
      tft.setTextSize(3);
      tft.setCursor(10, 65); tft.printf("%-5.1f", cacheTempAir); 
      tft.setTextSize(1); tft.setCursor(90, 65); tft.print("oC");
      tft.setTextSize(1); tft.setCursor(10, 90); tft.print("Air");

      tft.setTextSize(3);
      tft.setCursor(115, 65); tft.printf("%-5.1f", cacheTempMain);
      tft.setTextSize(1); tft.setCursor(195, 65); tft.print("oC");
      tft.setTextSize(1); tft.setCursor(115, 90); tft.print("Main");

      tft.setTextColor(TFT_SKYBLUE, TFT_BLACK);
      tft.setTextSize(3);
      tft.setCursor(220, 65); tft.printf("%-3s", extractedAirportsTemp.c_str());
      tft.setTextSize(1); tft.setCursor(295, 65); tft.print("oC");
      tft.setTextSize(1); tft.setCursor(220, 90); tft.print("Metar");

      // 3. LOWER WEATHER DRAWER DASHBOARD (Flicker-Free Overwrites)
      tft.setTextSize(2);
      tft.setTextColor(TFT_WHITE, TFT_BLACK);
      
      tft.setCursor(15, 135);
      tft.printf("Wind: %-18s", extractedWind.c_str());
      
      tft.setCursor(15, 165);
      tft.printf("Hum:  %-18s", extractedHumidity.c_str());
      
      tft.setCursor(15, 195);
      tft.printf("Baro: %-18s", extractedPressure.c_str());
      
      // ANIMATION 2: Draw spinning radar graphic at X=280, Y=143
      drawSpinningRadar(280, 143, 8, animationFrame);
      //animationFrame = (animationFrame + 1) % 12;
      
      static unsigned long lastAnim = 0;
      if (millis() - lastAnim > 100) {
        animationFrame++;
        lastAnim = millis();
      }

      // ANIMATION 3: Draw spinning RGB ball in lower right corner
      drawSpinningRGBBall(280, 200, 16, animationFrame);
      
      xSemaphoreGive(tftMutex);
    }

    cpuBusyMicros += micros() - loopStart;
    if (millis() - cpuSampleStart >= 1000) {
      cpuUsagePercent = (cpuBusyMicros >= 1000000) ? 100 : (uint8_t)((cpuBusyMicros * 100UL) / 1000000UL);
      cpuBusyMicros = 0;
      cpuSampleStart = millis();
    }

    vTaskDelay(pdMS_TO_TICKS(1000)); 
  }
}

void enterSleepMode() {
  if (systemSleeping) return;
  systemSleeping = true;

  tft.fillScreen(TFT_BLACK);
  tft.setBrightness(0);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);

  esp_sleep_enable_timer_wakeup(10ULL * 1000000ULL);
  //esp_sleep_enable_ext0_wakeup(GPIO_NUM_34, 1);
  esp_deep_sleep_start();
}

void TaskLDR(void *pvParameters) {
  for (;;) {
    int rawLDR = analogRead(ADC_PIN);
    cacheLDR = rawLDR;

    if (smoothedLDR == 0) {
      smoothedLDR = rawLDR;
    } else {
      smoothedLDR = (int)(smoothedLDR * (1.0f - LDR_FILTER_ALPHA) + rawLDR * LDR_FILTER_ALPHA);
    }

    int brightness = 255 - constrain(smoothedLDR, 0, 255);
    // float normalized = smoothedLDR / 4095.0;
    // normalized = pow(normalized, 1.8);  // gamma correction
    // int brightness = 255 * (1.0 - normalized);

    if (brightness < 0) brightness = 0;
    if (brightness > 255) brightness = 255;

    tft.setBrightness(brightness);

    // if (brightness <= 0) {
    //   enterSleepMode();
    // }
    if (brightness <= 0 && !otaInProgress) {
      enterSleepMode();
    }

    vTaskDelay(pdMS_TO_TICKS(150));
  }
}

// --- TASK 6: TOUCH DETECTION & ANALOG CLOCK DISPLAY ---
void TaskTouch(void *pvParameters) {
  static bool touchWasActive = false;

  for (;;) {
    uint16_t touchX, touchY;
    //bool touchActive = tft.getTouchRaw(&touchX, &touchY);

    bool touchActive = false;

    if (xSemaphoreTake(tftMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      touchActive = tft.getTouchRaw(&touchX, &touchY);
      xSemaphoreGive(tftMutex);
    }

    //if (touchActive && !touchWasActive) 
    if (touchActive && !touchWasActive && millis() - lastTouchTime > 300)
    {
      displayClockMode = !displayClockMode;
      lastTouchTime = millis();
    }

    touchWasActive = touchActive;

    // Auto-return to the dashboard after the timeout when the clock view is active.
    if (displayClockMode && (millis() - lastTouchTime) > CLOCK_DISPLAY_DURATION) {
      displayClockMode = false;
    }

    vTaskDelay(pdMS_TO_TICKS(100)); // Poll touch every 100ms
  }
}

// --- CLOCK DRAWING FUNCTIONS ---
void drawClockHand(int cx, int cy, int length, float angle, uint16_t color, int width) {
  int ex = cx + (int)(length * cos(angle - PI / 2.0));
  int ey = cy + (int)(length * sin(angle - PI / 2.0));
  
  if (width == 1) {
    tft.drawLine(cx, cy, ex, ey, color);
  } else {
    // Thicker line by drawing multiple parallel lines
    for (int i = -(width / 2); i <= (width / 2); i++) {
      int sx = cx + (int)(i * sin(angle - PI / 2.0));
      int sy = cy - (int)(i * cos(angle - PI / 2.0));
      int ex2 = sx + (int)(length * cos(angle - PI / 2.0));
      int ey2 = sy + (int)(length * sin(angle - PI / 2.0));
      tft.drawLine(sx, sy, ex2, ey2, color);
    }
  }
}

void drawAnalogClock(int cx, int cy, int radius) {
  drawClockFace(cx, cy, radius);
  drawClockHands(cx, cy, radius);
}

// Draw static parts of the clock (face, markers, center)
void drawClockFace(int cx, int cy, int radius) {
  // Draw clock face
  tft.fillCircle(cx, cy, radius, TFT_BLACK);
  tft.drawCircle(cx, cy, radius, TFT_WHITE);
  
  // Draw hour markers
  for (int i = 0; i < 12; i++) {
    float angle = (i * 30.0) * DEG_TO_RAD;
    int x1 = cx + (int)((radius - 8) * cos(angle - PI / 2.0));
    int y1 = cy + (int)((radius - 8) * sin(angle - PI / 2.0));
    int x2 = cx + (int)((radius - 3) * cos(angle - PI / 2.0));
    int y2 = cy + (int)((radius - 3) * sin(angle - PI / 2.0));
    tft.drawLine(x1, y1, x2, y2, TFT_WHITE);
  }
  
  // Draw center circle
  tft.fillCircle(cx, cy, 4, TFT_WHITE);
}

// Draw only the clock hands (changes each update)
void drawClockHands(int cx, int cy, int radius) {
  // Get current UTC time and convert to British local time manually.
  time_t now = time(nullptr);
  struct tm timeinfo;
  gmtime_r(&now, &timeinfo);

  int localHour = timeinfo.tm_hour + (isBritishSummerTime(now) ? 1 : 0);
  if (localHour >= 24) localHour -= 24;

  int hours = localHour % 12;
  int minutes = timeinfo.tm_min;
  int seconds = timeinfo.tm_sec;
  
  // Calculate angles
  float hourAngle = (hours * 30.0 + minutes * 0.5) * DEG_TO_RAD;
  float minuteAngle = (minutes * 6.0 + seconds * 0.1) * DEG_TO_RAD;
  float secondAngle = (seconds * 6.0) * DEG_TO_RAD;
  
  // Erase old hands by redrawing them in black
  if (lastHourAngle >= 0) {
    drawClockHand(cx, cy, (int)(radius * 0.5), lastHourAngle, TFT_BLACK, 3);
  }
  if (lastMinuteAngle >= 0) {
    drawClockHand(cx, cy, (int)(radius * 0.7), lastMinuteAngle, TFT_BLACK, 2);
  }
  if (lastSecondAngle >= 0) {
    drawClockHand(cx, cy, (int)(radius * 0.8), lastSecondAngle, TFT_BLACK, 1);
  }
  
  // Draw new hands
  drawClockHand(cx, cy, (int)(radius * 0.5), hourAngle, TFT_WHITE, 3);      // Hour hand
  drawClockHand(cx, cy, (int)(radius * 0.7), minuteAngle, TFT_LIGHTGRAY, 2); // Minute hand
  drawClockHand(cx, cy, (int)(radius * 0.8), secondAngle, TFT_RED, 1);        // Second hand
  
  // if (seconds % 5 == 0) {
  //     drawClockFace(cx, cy, radius);
  // }
  tft.fillCircle(cx, cy, 4, TFT_WHITE);

  // Store current angles for next erase
  lastHourAngle = hourAngle;
  lastMinuteAngle = minuteAngle;
  lastSecondAngle = secondAngle;
}

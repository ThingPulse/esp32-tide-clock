// SPDX-FileCopyrightText: 2023 ThingPulse Ltd., https://thingpulse.com
// SPDX-License-Identifier: MIT

#include <LittleFS.h>

#include <OpenFontRender.h>
#include <TJpg_Decoder.h>

#include "fonts/open-sans.h"
#include "GfxUi.h"

#include <JsonListener.h>
#include <OpenWeatherMapCurrent.h>
#include <OpenWeatherMapForecast.h>
#include <SunMoonCalc.h>
#include <TaskScheduler.h>

#include "connectivity.h"
#include "display.h"
#include "persistence.h"
#include "settings.h"
#include "util.h"
//
// CHATGPT SETUP
//
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
// ----------------------------------------------------------------------------
// Globals for platform
// ----------------------------------------------------------------------------
OpenFontRender ofr;
FT6236 ts = FT6236(TFT_HEIGHT, TFT_WIDTH);
TFT_eSPI tft = TFT_eSPI();
TFT_eSprite timeSprite = TFT_eSprite(&tft);
GfxUi ui = GfxUi(&tft, &ofr);

// ----------------------------------------------------------------------------
// Globals for Tides
// ----------------------------------------------------------------------------
String RightNow = "";
String NextHigh = "";
String NextHighHeight = "";
String NextLow = "";
String NextLowHeight = "";
String PrevHigh = "";
String PrevLow = "";
String s_NextHigh = "??:??";
String s_PrevHigh = "??:??";
String s_PrevLow = "??:??";
String s_NextLow = "??:??";
String s_UntilHigh = "??h ??m";
String s_UntilLow = "??h ??m";
int NumImages = 60; // How many images do we have available to display
int ImageNum = 0;   // Image number to display
int PrevImageNum = 0; // Image number from prior calculation -- used to decide if drawTides() is necessary
String TideStatus = "";

// time management variables for Weather(Sun/Moon) updating [now set to 6 hours]
int updateIntervalMillis = UPDATE_INTERVAL_MINUTES * 60 * 1000;
unsigned long lastTimeSyncMillis = 0;
unsigned long lastUpdateMillis = 0;

// time management variables for Tides recalculating (screen update only on ImageNum change) [now set to 1 minute]
int updateTideIntervalMillis = UPDATE_TIDE_RECALC_MINUTES * 60 * 1000;
unsigned long lastTideTimeSyncMillis = 0;
unsigned long lastTideUpdateMillis = 0;

const int16_t centerWidth = tft.width() / 2;

//
// For fetching Weather(Sun/Moon)
//
OpenWeatherMapCurrentData currentWeather;

Scheduler scheduler;

// ----------------------------------------------------------------------------
// Function prototypes (declarations) for Weather(Sun/Moon)
// ----------------------------------------------------------------------------
void drawAstro();
void drawProgress(const char *text, int8_t percentage);
void drawTimeAndDate();
void initJpegDecoder();
void initOpenFontRender();
bool pushImageToTft(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t *bitmap);
void syncTime();
void repaintEverything();
void updateData(boolean updateProgressBar);

// ----------------------------------------------------------------------------
// Function prototypes (declarations) for Tides
// ----------------------------------------------------------------------------
void updateTides(); // main routine to update Tide data
void calcTides();   // main routine to calculate Tides
void drawTides();   // main routine to draw Tides

int minutesBetween(const char *t2, const char *t1);
void addOrSubtractDays(struct tm *date, int daysToAdd);
String HHMMampm(String dateTimeStr);
String addMinutesToDate(const String &dateStr, int minutesToAdd);
bool display_is_asleep = false;

// Global structure, array, and counter to hold results from NOAA
struct NOAAtides
{
  // const char *NOAAtime;
  // const char *NOAAheight;
  // const char *NOAAhilow;
  String NOAAtime;
  String NOAAheight;
  String NOAAhilow;
};
NOAAtides fetchedTides[20]; // or whatever size you need
int fetchedCount = 0;
int fetchedMax = 0;
String temptime = "";

Task clockTask(1000, TASK_FOREVER, &drawTimeAndDate);

// Helper: format date as YYYYMMDD
String getFormattedDate(int year, int month, int day)
{
  char buf[9];
  snprintf(buf, sizeof(buf), "%04d%02d%02d", year, month, day);
  return String(buf);
}

// Helper: convert ISO-like NOAA time ("2025-11-12 04:32") to comparable integer
// Returns YYYYMMDDHHMM as an unsigned long
unsigned long parseTimeToNumber(const char *timeStr)
{
  int year, month, day, hour, minute;
  sscanf(timeStr, "%4d-%2d-%2d %2d:%2d", &year, &month, &day, &hour, &minute);
  return (unsigned long)(year * 100000000 + month * 1000000 + day * 10000 + hour * 100 + minute);
}

// ----------------------------------------------------------------------------
// setup() - do one-time actions (activating tasks, etc.)
// ----------------------------------------------------------------------------
void setup(void)
{
  Serial.begin(115200);
  while (!Serial)
    ;
  delay(1000);

  logBanner();
  logMemoryStats();

  initJpegDecoder();
  initTouchScreen(&ts);
  initTft(&tft);
  timeSprite.createSprite(timeSpritePos.width, timeSpritePos.height);
  logDisplayDebugInfo(&tft);

  initFileSystem();
  initOpenFontRender();

  scheduler.init();
  scheduler.addTask(clockTask);
  clockTask.enable();
}

// ----------------------------------------------------------------------------
// loop() - main loop that drives everything
// ----------------------------------------------------------------------------
void loop(void)
{
  //
  // IF -- If it is time to update Weather(Sun/Moon), then do a full fetch/calc/paint using repaintEverything() -- including both Weather(Sun/Moon) and Tides
  //
  // update if
  //     (never (successfully) updated before OR last sync too far back)
  // AND (the display is not asleep)
  //
  if ((lastTimeSyncMillis == 0 ||
       lastUpdateMillis == 0 ||
       (millis() - lastUpdateMillis) > updateIntervalMillis) &
      (display_is_asleep == false))
  {
    repaintEverything();
    
    //****************************************************************************************
    // We want to recalculate once per minute and redraw whenever the ImageNum has changed
    //****************************************************************************************
       
    //
    // ELSE IF -- If it is time to recalc TIDES, do it, and repaint Tides only if ImageNum has changed.  No Tides fetch -- that is done only in conjunction with Weather(Sun/Moon)
    //
    // update if
    //     (never (successfully) updated before OR last sync too far back)
    // AND (the display is not asleep)
    //
  }
  else if ((lastTideTimeSyncMillis == 0 ||
            lastTideUpdateMillis == 0 ||
            (millis() - lastTideUpdateMillis) > updateTideIntervalMillis) &
           (display_is_asleep == false))
  {
    calcTides();  
    log_i("Calculating Tides. ImageNum=%d, PrevImageNum=%d",ImageNum,PrevImageNum);
    lastTideUpdateMillis = millis();  
    // NOTE: added "or 1 = 1" to force the repaint with every recalc (currently set at 1 minute).  This keeps "UNTIL" times accurate.
    if (ImageNum != PrevImageNum || 1 == 1) // After our recalc, if ImageNum has changed, then blank Tides part of screen and draw the Tides in
    {
      tft.fillRect(0, 92, TFT_WIDTH, 355 - 92, TFT_BLACK); // Fill the Tides portion of the screen with black so text does not over write and get muddled
      drawTides();
    }
  }

  //
  // Check screen for touches
  //
  if (ts.touched())
  {
    TS_Point p = ts.getPoint();

    uint16_t touchX = p.x;
    uint16_t touchY = p.y;

    //
    // toggle sleep mode (darken screen) or wake up based on touch
    //

    if (display_is_asleep)
    {
      display_is_asleep = false;
      repaintEverything(); // this is a full fetch/calc/paint using repaintEverything() -- including both Weather(Sun/Moon) and Tides
      log_i("Display awakened and fetch/calc/paint done.");
    }
    else
    {
      display_is_asleep = true;
      tft.fillScreen(TFT_BLACK);
      ofr.setFontSize(18);
      ofr.cdrawString("Sleeping.  Touch to Wake.", centerWidth, 230);
      log_i("Display put to sleep.  No more fetch/calc/paint done until awakened.");
    }

    log_i("Touch coordinates: x=%d, y=%d", touchX, touchY);
    // Debouncing; avoid returning the same touch multiple times.
    delay(100);
  }
  scheduler.execute();
}

//
// Fetch and Update Tide info
//
void updateTides()
{
  // Get current time/date
  struct tm timeinfo2;
  if (!getLocalTime(&timeinfo2))
  {
    Serial.println("Failed to obtain time");
    return;
  }
// Get RightNow in matching format to how NOAA data comes in
  char rn[17];
  strftime(rn, sizeof(rn), "%F %R", &timeinfo2);
  RightNow = String(rn);

  // Get the begin and end dates to pull from NOAA.  Should be day before through day after curren date/time.

  // Add one day and put into end_date
  addOrSubtractDays(&timeinfo2, 1);

  char sdate[9]; // Buffer to hold "yyyymmdd" string + null terminator
  strftime(sdate, sizeof(sdate), "%Y%m%d", &timeinfo2);
  String end_date = String(sdate);

  // Subtract two days (to get prior date) and put into begin_date
  addOrSubtractDays(&timeinfo2, -2);

  strftime(sdate, sizeof(sdate), "%Y%m%d", &timeinfo2);
  String begin_date = String(sdate);

  // ==== Build NOAA URL ====
  String url = "https://api.tidesandcurrents.noaa.gov/api/prod/datagetter";
  url += "?product=predictions";
  url += "&application=esp32_tide";
  url += "&datum=" DATUM;
  url += "&station=" + String(REF_STATION_ID);
  url += "&time_zone=lst_ldt";
  url += "&units=english";
  url += "&interval=hilo"; // Only high/low tides
  url += "&format=json";
  url += "&begin_date=" + begin_date;
  url += "&end_date=" + end_date;
  // =========================

  Serial.println("\nRequesting URL:");
  Serial.println(url);

  HTTPClient http;
  http.begin(url);
  int httpCode = http.GET();

  if (httpCode <= 0)
  {
    Serial.printf("HTTP request failed: %s\n", http.errorToString(httpCode).c_str());
    return;
  }

  Serial.printf("HTTP GET... code: %d\n", httpCode);
  if (httpCode != HTTP_CODE_OK)
  {
    Serial.println("Bad response from server");
    http.end();
    return;
  }

  String payload = http.getString();
  http.end();

  // ==== Parse JSON ====
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload);

  if (err)
  {
    Serial.print("JSON parse error: ");
    Serial.println(err.c_str());
    return;
  }

  JsonArray predictions = doc["predictions"];
  if (predictions.isNull())
  {
    Serial.println("No tide predictions found.");
    return;
  }

  Serial.printf("Fetched %u tide records\n", predictions.size());

  // ==== Adjust time and height values ====
  Serial.println("\n--- Adjusting time and height values from Baltimore to Claiborne ---");
  for (JsonObject p : predictions)
  {
    const char *time = p["t"];
    const char *value = p["v"];
    const char *type = p["type"];

    String updatedTime;
    if (strcmp(type, "H") == 0) updatedTime = addMinutesToDate(String(time), TIME_OFFSET_HIGH_TIDE);  // Adjust for offset between Baltimore and Claiborne
    if (strcmp(type, "L") == 0) updatedTime = addMinutesToDate(String(time), TIME_OFFSET_LOW_TIDE);  // Adjust for offset between Baltimore and Claiborne
    p["t"] = updatedTime; // replace the value in the Json document directly

    // ?? still need to add logic for updating the "v" value with offsets
    float updatedHeight = 0;
    if (strcmp(type, "H") == 0) {
      updatedHeight = p["v"].as<float>() * HEIGHT_OFFSET_HIGH_TIDE;  // Adjust for offset between Baltimore and Claiborne
    }
    if (strcmp(type, "L") == 0) {
      updatedHeight = p["v"].as<float>() * HEIGHT_OFFSET_LOW_TIDE;  // Adjust for offset between Baltimore and Claiborne  
    } 
    p["v"] = String(updatedHeight,3); // replace the value in the Json document directly

    //Serial.printf("%s — %s ft — %s\n", time, value, tideType.c_str());
  }

  // SORT ASCENDING JUST IN CASE it does not come back that way from NOAA (though it usually does)
  Serial.println("\n--- Sorting (Ascending) ---");
  bool swapped;
  size_t n = predictions.size();

  do
  {
    swapped = false;
    for (size_t i = 0; i < n - 1; i++)
    {
      const char *time3 = predictions[i]["t"];
      const char *time4 = predictions[i + 1]["t"];

      // Compare as strings (ISO 8601 time sorts correctly lexicographically)
      if (strcmp(time3, time4) > 0)
      {
        // Swap entire objects
        JsonObject temp3 = predictions[i];
        JsonObject temp4 = predictions[i + 1];

        // // Create temporary copies
        JsonDocument tempDoc3;
        JsonDocument tempDoc4;
        tempDoc3.set(temp3);
        tempDoc4.set(temp4);

        // Overwrite values
        temp3.set(tempDoc4.as<JsonObject>());
        temp4.set(tempDoc3.as<JsonObject>());

        swapped = true;
      }
    }
    n--; // One less comparison per pass
  } while (swapped);

  // ==== Print Results ====
  Serial.println("\n--- High / Low Tide Predictions (Ascending) ---");
  for (JsonObjectConst p : predictions)
  {
    const char *time = p["t"];
    const char *value = p["v"];
    const char *type = p["type"];
    String tideType = (strcmp(type, "H") == 0) ? "High Tide" : "Low Tide";

    Serial.printf("%s — %s ft — %s\n", time, value, tideType.c_str());
  }
  Serial.println("-------------------------------------------");

  //
  // Copy JSON array to standard array for sharing across functions
  //
  Serial.println("\n--- Moving to standard Array ---");
  fetchedCount = 0;
  // for (JsonObjectConst p : predictions)
  // {
  //   fetchedTides[fetchedCount].NOAAtime = (const char *)p["t"];
  //   fetchedTides[fetchedCount].NOAAheight = (const char *)p["v"];
  //   fetchedTides[fetchedCount].NOAAhilow = (const char *)p["type"];
  //   Serial.printf("%s — %s ft — %s\n", fetchedTides[fetchedCount].NOAAtime, fetchedTides[fetchedCount].NOAAheight, fetchedTides[fetchedCount].NOAAhilow);

  //   fetchedCount++;
  // }
  for (JsonObjectConst p : predictions)
  {
    if (fetchedCount >= 20) break;  // safety cap

    fetchedTides[fetchedCount].NOAAtime   = p["t"].as<const char*>();
    fetchedTides[fetchedCount].NOAAheight = p["v"].as<const char*>();
    fetchedTides[fetchedCount].NOAAhilow  = p["type"].as<const char*>();

    fetchedCount++;
  }
  fetchedMax = fetchedCount - 1;

  // // ==== Print Results ====
  // Serial.println("\n--- Standard Array to be passed ---");
  // for (fetchedCount = 0; fetchedCount < fetchedMax; fetchedCount++)
  // {
  //   Serial.printf("%s — %s ft — %s\n", fetchedTides[fetchedCount].NOAAtime.c_str(), fetchedTides[fetchedCount].NOAAheight.c_str(), fetchedTides[fetchedCount].NOAAhilow.c_str());
  // }
  // Serial.println("-------------------------------------------");

  
}

// ----------------------------------------------------------------------------
// Calculate TIDE data points
// ----------------------------------------------------------------------------
void calcTides()
{
  // Get current time/date
  struct tm timeinfo2;
  if (!getLocalTime(&timeinfo2))
  {
    Serial.println("Failed to obtain time");
    return;
  }
  // Get RightNow in matching format to how NOAA data comes in
  char rn[17];
  strftime(rn, sizeof(rn), "%F %R", &timeinfo2);
  RightNow = String(rn);
//
  // Loop through (ascending) to find the NextHigh and the NextLow tides
  //
  NextHigh = "";
  NextHighHeight = "";
  NextLow = "";
  NextLowHeight = "";
  for (fetchedCount = 0; fetchedCount < fetchedMax; fetchedCount++)
  {
    //    Serial.printf("%s — %s ft — %s\n", fetchedTides[fetchedCount].NOAAtime.c_str(), fetchedTides[fetchedCount].NOAAheight.c_str(), fetchedTides[fetchedCount].NOAAhilow.c_str());
    //log_i("fetchedCount=%d, NOAAtime=%s, NOAAheight=%s, NOAAholow=%s", fetchedCount, fetchedTides[fetchedCount].NOAAtime.c_str(), fetchedTides[fetchedCount].NOAAheight.c_str(), fetchedTides[fetchedCount].NOAAhilow.c_str());
    if (strcmp(fetchedTides[fetchedCount].NOAAhilow.c_str(), "H") == 0 && strcmp(fetchedTides[fetchedCount].NOAAtime.c_str(), RightNow.c_str()) > 0 && strcmp(NextHigh.c_str(), "") == 0)
      {
        NextHigh = String(fetchedTides[fetchedCount].NOAAtime.c_str());
        NextHighHeight = String(fetchedTides[fetchedCount].NOAAheight.c_str()) + " ft";
      }
    if (strcmp(fetchedTides[fetchedCount].NOAAhilow.c_str(), "L") == 0 && strcmp(fetchedTides[fetchedCount].NOAAtime.c_str(), RightNow.c_str()) > 0 && strcmp(NextLow.c_str(), "") == 0)
      {
        NextLow = String(fetchedTides[fetchedCount].NOAAtime.c_str());
        NextLowHeight = String(fetchedTides[fetchedCount].NOAAheight.c_str()) + " ft";
      }
  }

  //
  // Loop through (descending) to find the PrevHigh and the PrevLow tides
  //
  PrevHigh = "";
  PrevLow = "";
  for (fetchedCount = fetchedMax - 1; fetchedCount >= 0; fetchedCount--)
  {
    if (strcmp(fetchedTides[fetchedCount].NOAAhilow.c_str(), "H") == 0 && strcmp(fetchedTides[fetchedCount].NOAAtime.c_str(), RightNow.c_str()) <= 0 && strcmp(PrevHigh.c_str(), "") == 0)
      PrevHigh = String(fetchedTides[fetchedCount].NOAAtime);
    if (strcmp(fetchedTides[fetchedCount].NOAAhilow.c_str(), "L") == 0 && strcmp(fetchedTides[fetchedCount].NOAAtime.c_str(), RightNow.c_str()) <= 0 && strcmp(PrevLow.c_str(), "") == 0)
      PrevLow = String(fetchedTides[fetchedCount].NOAAtime.c_str());
  }
  //
  // Rest of calculations
  //
  int MinToHigh = minutesBetween(NextHigh.c_str(), RightNow.c_str()); // How many minutes to high tide
  int MinToLow = minutesBetween(NextLow.c_str(), RightNow.c_str());   // How many minutes to low tide
  int MinCycle = 0;                                                   // How many minutes in this tide cycle (from low to high or high to low)
  int MinInto = 0;                                                    // How many minutes into the cycle are we?

  if (MinToLow < MinToHigh)
  { // Tide is Falling
    MinCycle = minutesBetween(NextLow.c_str(), PrevHigh.c_str());
    MinInto = minutesBetween(RightNow.c_str(), PrevHigh.c_str());
    ImageNum = ((float)MinInto / MinCycle) * NumImages / 2;
    TideStatus = "Falling";
  }
  if (MinToLow >= MinToHigh)
  { // Tide is Rising
    MinCycle = minutesBetween(NextHigh.c_str(), PrevLow.c_str());
    MinInto = minutesBetween(RightNow.c_str(), PrevLow.c_str());
    ImageNum = (((float)MinInto / MinCycle) * (NumImages / 2)) + (NumImages / 2);
    TideStatus = "Rising";
  }

  log_i("RightNow=%s, TideStatus=%s", RightNow.c_str(), TideStatus.c_str());
  log_i("NextHigh=%s, NextLow=%s, PrevHigh=%s, PrevLow=%s", NextHigh.c_str(), NextLow.c_str(), PrevHigh.c_str(), PrevLow.c_str());
  log_i("NextHighHeight=%s, NextLowHeight=%s", NextHighHeight.c_str(), NextLowHeight.c_str());
  log_i("MinToHigh=%d, MinToLow=%d, MinCYcle=%d, MinInto=%d, ImageNum=%d", MinToHigh, MinToLow, MinCycle, MinInto, ImageNum);

  s_NextHigh = HHMMampm(NextHigh);
  s_PrevHigh = HHMMampm(PrevHigh);
  s_PrevLow = HHMMampm(PrevLow);
  s_NextLow = HHMMampm(NextLow);

  // Format "Until" strings
  unsigned int UntilHours;
  unsigned int UntilMinutes;
  UntilHours = MinToHigh / 60;
  UntilMinutes = MinToHigh % 60;
  s_UntilHigh = "" + String(UntilHours) + "h " + String(UntilMinutes) + "m";

  UntilHours = MinToLow / 60;
  UntilMinutes = MinToLow % 60;
  s_UntilLow = "" + String(UntilHours) + "h " + String(UntilMinutes) + "m";
}

//-----------------------------------------------------------------------
// Helper Functions
// ----------------------------------------------------------------------------
// --------------------------------------------------------
// Add (or subtract) minutes from a string "YYYY-MM-DD HH:MM"
// Returns a String with the same format.
// --------------------------------------------------------
String addMinutesToDate(const String &dateStr, int minutesToAdd)
{
  struct tm t = {0};

  // Parse input date string
  sscanf(dateStr.c_str(), "%d-%d-%d %d:%d",
         &t.tm_year, &t.tm_mon, &t.tm_mday,
         &t.tm_hour, &t.tm_min);

  t.tm_year -= 1900; // tm struct expects years since 1900
  t.tm_mon -= 1;     // months 0–11

  // Convert to time_t
  time_t raw = mktime(&t);

  // Add minutes
  raw += minutesToAdd * 60;

  // Convert back to struct tm
  struct tm *newTime = localtime(&raw);

  char buffer[20];
  sprintf(buffer, "%04d-%02d-%02d %02d:%02d",
          newTime->tm_year + 1900,
          newTime->tm_mon + 1,
          newTime->tm_mday,
          newTime->tm_hour,
          newTime->tm_min);
  //log_i("original=%s, buffer=%s", dateStr.c_str(), buffer);
  return String(buffer);
}

String HHMMampm(String dateTimeStr)
{
  // Extract the hour and minute substrings from the input string (YYYY-MM-DD HH:MM)
  // The hour is at index 11 and 12
  // The minute is at index 14 and 15
  String hourStr = dateTimeStr.substring(11, 14);
  String minuteStr = dateTimeStr.substring(14, 17);

  // Convert hour string to an integer
  int hour = hourStr.toInt();
  String ampm;

  // Determine AM/PM and convert hour to 12-hour format
  if (hour >= 0 && hour < 12)
  {
    ampm = "am";
    if (hour == 0)
    {
      hour = 12; // 00:xx is 12:xx am
    }
  }
  else
  {
    ampm = "pm";
    if (hour > 12)
    {
      hour -= 12; // 13:xx is 01:xx pm, etc.
    }
  }
  hourStr = "0" + String(hour);
  hourStr = hourStr.substring(hourStr.length() - 2);
  String ss = hourStr + ":" + minuteStr + " " + ampm;
  return ss;
}

void addOrSubtractDays(struct tm *date, int daysToAdd)
{
  // Define one day in seconds
  const time_t ONE_DAY_SEC = 24 * 60 * 60;

  // Convert the struct tm to a time_t timestamp (local time)
  // mktime() normalizes the structure and returns a time_t value
  time_t date_seconds = mktime(date);
  if (date_seconds == -1)
  {
    // Handle error (e.g., invalid time structure)
    Serial.println("Error converting to time_t");
    return;
  }

  // Add or subtract the desired number of days in seconds
  date_seconds += (daysToAdd * ONE_DAY_SEC);

  // Convert the new time_t back to a struct tm in local time
  // localtime() updates the entire structure with correct values
  struct tm *new_date = localtime(&date_seconds);

  // Copy the updated data back to the original structure pointer
  if (new_date != nullptr)
  {
    *date = *new_date;
  }
  else
  {
    Serial.println("Error converting back to struct tm");
  }
}
int minutesBetween(const char *t2, const char *t1)
{
  struct tm tm1 = {0}, tm2 = {0};

  // Parse timestamps: "YYYY-MM-DD HH:MM"
  sscanf(t1, "%d-%d-%d %d:%d",
         &tm1.tm_year, &tm1.tm_mon, &tm1.tm_mday,
         &tm1.tm_hour, &tm1.tm_min);

  sscanf(t2, "%d-%d-%d %d:%d",
         &tm2.tm_year, &tm2.tm_mon, &tm2.tm_mday,
         &tm2.tm_hour, &tm2.tm_min);

  tm1.tm_year -= 1900;
  tm2.tm_year -= 1900;
  tm1.tm_mon -= 1;
  tm2.tm_mon -= 1;

  time_t time1 = mktime(&tm1);
  time_t time2 = mktime(&tm2);

  long diffSeconds = difftime(time2, time1);
  return diffSeconds / 60; // convert to minutes
}
//-----------------------------------------------------------------------
// DRAW Functions
// ----------------------------------------------------------------------------
void drawTides()
{
  log_i("Drawing Tides. ImageNum=%d, PrevImageNum=%d",ImageNum,PrevImageNum);
  ofr.setFontSize(18);

  String s_ImageNum = "00";
  s_ImageNum = "0" + String(ImageNum);
  s_ImageNum = s_ImageNum.substring(s_ImageNum.length() - 2);
  String s_TideImage = "/tides/Tide" + s_ImageNum + ".jpg";

  ui.drawJpg(String(s_TideImage).c_str(), 80, 140); // jpg (small and clear) - cropped at 170 x 170

  // Repaint the text since it overlaps the image edges a bit
  ofr.drawString("PREV HIGH", 0, 95);
  ofr.cdrawString("NEXT HIGH", centerWidth, 95);
  ofr.rdrawString("UNTIL HIGH", tft.width(), 95);

  ofr.drawString(s_PrevHigh.c_str(), 0, 115);
  ofr.cdrawString(s_NextHigh.c_str(), centerWidth, 115);
  ofr.rdrawString(s_UntilHigh.c_str(), tft.width(), 115);

  ofr.drawString(s_PrevLow.c_str(), 0, 305);
  ofr.cdrawString(s_NextLow.c_str(), centerWidth, 305);
  ofr.rdrawString(s_UntilLow.c_str(), tft.width(), 305);

  ofr.drawString("PREV LOW", 0, 325);
  ofr.cdrawString("NEXT LOW", centerWidth, 325);
  ofr.rdrawString("UNTIL LOW", tft.width(), 325);

 if (TideStatus == "Rising")
  {
    ofr.rdrawString(NextHighHeight.c_str(), tft.width(), 150);
    ui.drawJpg("/tides/Rising.jpg", tft.width() - 48, 175);
    ofr.rdrawString("Tide is ", tft.width(), 240);
    ofr.rdrawString("Rising ", tft.width(), 260);
  }
  if (TideStatus == "Falling")
  {
    ofr.rdrawString("Tide is ", tft.width(), 150);
    ofr.rdrawString("Falling ", tft.width(), 170);
    ui.drawJpg("/tides/Falling.jpg", tft.width() - 48, 195);  
    ofr.rdrawString(NextLowHeight.c_str(), tft.width(), 260);
  }
  // if (TideStatus == "Rising")
  // {
  //   ofr.rdrawString("Tide is ", tft.width(), 230);
  //   ofr.rdrawString("Rising ", tft.width(), 250);
  //   ui.drawJpg("/tides/Rising.jpg", tft.width() - 48, 160);
  // }
  // if (TideStatus == "Falling")
  // {
  //   ofr.rdrawString("Tide is ", tft.width(), 160);
  //   ofr.rdrawString("Falling ", tft.width(), 180);
  //   ui.drawJpg("/tides/Falling.jpg", tft.width() - 48, 210);
  // }

  //
  // Announce LOW or HIGH tide if within about 30-40 min (3 images) of actual
  //
  if (ImageNum == (NumImages / 2) | ImageNum == (NumImages / 2) + 1 | ImageNum == (NumImages / 2) - 1)
  {
    ofr.setFontSize(24);
    ofr.cdrawString("LOW-TIDE", centerWidth + 2, 180, 0x0000); // draw in black
    ofr.setFontSize(18);
  }
  if (ImageNum == 0 | ImageNum == 1 | ImageNum == NumImages - 1)
  {
    ofr.setFontSize(24);
    ofr.cdrawString("HIGH-TIDE", centerWidth + 2, 235, 0x0000); // draw in black
    ofr.setFontSize(18);
  }
PrevImageNum = ImageNum; // reset the PrevImageNum so we will be able to tell when to repaint the next time
}
void drawAstro()
{
  time_t tnow = time(nullptr);
  struct tm *nowUtc = gmtime(&tnow);

  SunMoonCalc smCalc = SunMoonCalc(mkgmtime(nowUtc), currentWeather.lat, currentWeather.lon);
  const SunMoonCalc::Result result = smCalc.calculateSunAndMoonData();

  ofr.setFontSize(24);
  ofr.cdrawString(SUN_MOON_LABEL[0].c_str(), 60, 365);
  ofr.cdrawString(SUN_MOON_LABEL[1].c_str(), tft.width() - 60, 365);

  ofr.setFontSize(18);
  // Sun
  strftime(timestampBuffer, 26, UI_TIME_FORMAT_NO_SECONDS, localtime(&result.sun.rise));
  ofr.cdrawString(timestampBuffer, 60, 400);
  strftime(timestampBuffer, 26, UI_TIME_FORMAT_NO_SECONDS, localtime(&result.sun.set));
  ofr.cdrawString(timestampBuffer, 60, 425);

  // Moon
  strftime(timestampBuffer, 26, UI_TIME_FORMAT_NO_SECONDS, localtime(&result.moon.rise));
  ofr.cdrawString(timestampBuffer, tft.width() - 60, 400);
  strftime(timestampBuffer, 26, UI_TIME_FORMAT_NO_SECONDS, localtime(&result.moon.set));
  ofr.cdrawString(timestampBuffer, tft.width() - 60, 425);

  // Moon icon
  int imageIndex = round(result.moon.age * NUMBER_OF_MOON_IMAGES / LUNAR_MONTH);
  if (imageIndex == NUMBER_OF_MOON_IMAGES)
    imageIndex = NUMBER_OF_MOON_IMAGES - 1;
  ui.drawBmp("/moon/m-phase-" + String(imageIndex) + ".bmp", centerWidth - 37, 365);

  ofr.setFontSize(14);
  ofr.cdrawString(MOON_PHASES[result.moon.phase.index].c_str(), centerWidth, 455);

  log_i("Moon phase: %s, illumination: %f, age: %f -> image index: %d",
        result.moon.phase.name.c_str(), result.moon.illumination, result.moon.age, imageIndex);
}

void drawProgress(const char *text, int8_t percentage)
{
  ofr.setFontSize(24);
  int pbWidth = tft.width() - 100;
  int pbX = (tft.width() - pbWidth) / 2;
  int pbY = 260;
  int progressTextY = 210;

  tft.fillRect(0, progressTextY, tft.width(), 40, TFT_BLACK);
  ofr.cdrawString(text, centerWidth, progressTextY);
  ui.drawProgressBar(pbX, pbY, pbWidth, 15, percentage, TFT_WHITE, TFT_TP_BLUE);
}

void drawSeparator(uint16_t y)
{
  tft.drawFastHLine(10, y, tft.width() - 2 * 15, 0x4228);
}

void drawTimeAndDate()
{
  timeSprite.fillSprite(TFT_BLACK);
  ofr.setDrawer(timeSprite);

  // Date
  ofr.setFontSize(16);
  ofr.cdrawString(
      String(WEEKDAYS[getCurrentWeekday()] + ", " + getCurrentTimestamp(UI_DATE_FORMAT)).c_str(),
      centerWidth,
      10);

  // Time
  ofr.setFontSize(24); // was 48
  // centering that string would look optically odd for 12h times -> manage pos manually
  // ofr.drawString(getCurrentTimestamp(UI_TIME_FORMAT).c_str(), timePosX, 25);
  ofr.cdrawString(getCurrentTimestamp(UI_TIME_FORMAT).c_str(), centerWidth, 25);
  timeSprite.pushSprite(timeSpritePos.x, timeSpritePos.y);

  // set the drawer back since we temporarily changed it to the time sprite above
  ofr.setDrawer(tft);
}

void initJpegDecoder()
{
  // The JPEG image can be scaled by a factor of 1, 2, 4, or 8 (default: 0)
  TJpgDec.setJpgScale(1);
  // The decoder must be given the exact name of the rendering function
  TJpgDec.setCallback(pushImageToTft);
}

void initOpenFontRender()
{
  ofr.loadFont(opensans, sizeof(opensans));
  ofr.setDrawer(tft);
  ofr.setFontColor(TFT_WHITE);
  ofr.setBackgroundColor(TFT_BLACK);
}

// Function will be called as a callback during decoding of a JPEG file to
// render each block to the TFT.
bool pushImageToTft(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t *bitmap)
{
  // Stop further decoding as image is running off bottom of screen
  if (y >= tft.height())
  {
    return 0;
  }

  // Automatically clips the image block rendering at the TFT boundaries.
  tft.pushImage(x, y, w, h, bitmap);

  // Return 1 to decode next block
  return 1;
}

void syncTime()
{
  if (initTime())
  {
    lastTimeSyncMillis = millis();
    lastTideTimeSyncMillis = lastTimeSyncMillis;
    setTimezone(TIMEZONE);
    log_i("Current local time: %s", getCurrentTimestamp(SYSTEM_TIMESTAMP_FORMAT).c_str());
  }
}

//
// Everything gets repainted (and refetched and recalculated) below.
// This is called at each SunMoon Interval and when waking from sleep
//

void repaintEverything()
{
  tft.fillScreen(TFT_BLACK);
  ui.drawLogo();

  ofr.setFontSize(16);
  ofr.cdrawString(APP_NAME, centerWidth, tft.height() - 50);
  ofr.cdrawString(VERSION, centerWidth, tft.height() - 30);

  drawProgress("Starting WiFi...", 20);
  if (WiFi.status() != WL_CONNECTED)
  {
    startWiFi();
  }

  drawProgress("Synchronizing Time...", 40);
  syncTime();

  updateData(true);

  updateTides();
  calcTides();
  drawProgress("Updating Tides...", 80);
  delay(1000);

  drawProgress("Ready", 100);
  delay(1000);
  lastUpdateMillis = millis();
  lastTideUpdateMillis = lastUpdateMillis;

  tft.fillScreen(TFT_BLACK);

  drawTimeAndDate();
  drawSeparator(59);
  ofr.setFontSize(18);
  String TidesBasedOn = "Tides are for " STATION_NAME;
  ofr.cdrawString(TidesBasedOn.c_str(), centerWidth, 62);
  drawSeparator(90);
  drawTides();
  drawSeparator(355);
  drawAstro();
}

void updateData(boolean updateProgressBar)
{
  if (updateProgressBar)
    drawProgress("Updating Sun/Moon...", 60);
  OpenWeatherMapCurrent *currentWeatherClient = new OpenWeatherMapCurrent();
  currentWeatherClient->setMetric(IS_METRIC);
  currentWeatherClient->setLanguage(OPEN_WEATHER_MAP_LANGUAGE);
  currentWeatherClient->updateCurrentById(&currentWeather, OPEN_WEATHER_MAP_API_KEY, OPEN_WEATHER_MAP_LOCATION_ID);
  delete currentWeatherClient;
  currentWeatherClient = nullptr;
  log_i("Current weather in %s: %s, %.1f°", currentWeather.cityName.c_str(), currentWeather.description.c_str(), currentWeather.feelsLike);
}

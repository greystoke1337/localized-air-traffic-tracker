#pragma once
#include "lgfx_config.h"
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include "config.h"
#include "types.h"

// ─── Hardware ─────────────────────────────────────────
extern LGFX       tft;
extern WebServer  setupServer;
extern DNSServer  dnsServer;

// ─── WiFi ─────────────────────────────────────────────
extern char WIFI_SSID[64];
extern char WIFI_PASS[64];

// ─── Proxy ────────────────────────────────────────────
extern const char* PROXY_HOST;
extern const int   PROXY_PORT;

// ─── Location ─────────────────────────────────────────
extern float HOME_LAT;
extern float HOME_LON;
extern float GEOFENCE_KM;
extern int   ALT_FLOOR_FT;
extern char  LOCATION_NAME[32];
extern char  HOME_QUERY[128];
extern bool  needsGeocode;

// ─── Geofence presets ─────────────────────────────────
extern const float GEO_PRESETS[];
extern const int   GEO_COUNT;
extern int         geoIndex;

// ─── SD state ─────────────────────────────────────────
#if HAS_SD
extern bool sdAvailable;
#endif

// ─── Touch ────────────────────────────────────────────
#if HAS_TOUCH
extern uint16_t touchCalData[8];
extern bool     touchReady;
#endif

// ─── Screen ───────────────────────────────────────────
extern ScreenMode currentScreen;
extern ScreenMode previousScreen;

// ─── Weather ──────────────────────────────────────────
extern WeatherData wxData;
extern bool        wxReady;
extern int         wxCountdown;
extern int         lastMinute;

// ─── Flights ──────────────────────────────────────────
extern Flight flights[20];
extern Flight newFlights[20];
extern DynamicJsonDocument g_jsonDoc;
extern int           flightCount;
extern int           flightIndex;
extern int           countdown;
extern bool          isFetching;
extern volatile bool otaActive;
extern bool          usingCache;
extern int           dataSource;
extern unsigned long lastTick;
extern unsigned long lastCycle;
extern time_t        cacheTimestamp;

// ─── Direct API robustness ────────────────────────────
extern int           directApiFailCount;
extern unsigned long directApiNextRetryMs;

// ─── Session log ──────────────────────────────────────
extern char loggedCallsigns[MAX_LOGGED][12];
extern int  loggedCount;

// ─── Unknown tracking ────────────────────────────────
extern char loggedUnknowns[MAX_UNKNOWNS][6];
extern int  loggedUnknownCount;

// ─── Diagnostics ──────────────────────────────────────
extern unsigned long lastDiagMs;

// ─── Tracking mode ────────────────────────────────────
extern bool  trackingMode;
extern char  trackCallsign[12];
extern float trackProgress;
extern char  trackTerritory[48];
extern int   trackCountdown;

// ─── Forward declarations ─────────────────────────────
// helpers.ino
bool wifiOk();
void logTs(const char* tag, const char* fmt, ...);
bool alreadyLogged(const char* cs);
const Airline* getAirline(const char* cs);
const char* getAircraftTypeName(const char* code);
const char* getAircraftCategory(const char* code);
FlightStatus deriveStatus(int alt, int vs, float dist);
const char* statusLabel(FlightStatus s);
uint16_t statusColor(FlightStatus s);
uint16_t distanceColor(float dist_km, float max_km);
void toUpperStr(char* s);
const char* dataSourceLabel();
void sortFlightsByDist(Flight* f, int count);
float haversineKm(float lat1, float lon1, float lat2, float lon2);
int apiRadiusNm();
void formatAlt(int alt, char* buf, int len);
void diagReport();

// display.ino
void drawHeader();
void drawNavBar();
void drawStatusBar();
void renderFlight(const Flight& f);
void renderWeather();
void renderMessage(const char* line1, const char* line2 = nullptr);
void bootSequence();
void drawOtaProgress(int pct);
void drawProgressBar(float progress, const char* dep, const char* arr);
void drawTerritoryLine(const char* territory);
void renderTrackFlight(const Flight& f);

// network.ino
int fetchAndParseDirectAPI();
int extractFlights(DynamicJsonDocument& doc);
void fetchFlights();
enum : uint32_t { NET_FLIGHTS = 1, NET_TRACK = 2, NET_WEATHER = 4, NET_HEARTBEAT = 8 };
void startNetTask();
void requestNet(uint32_t jobs);
void requestFlights();
bool netPending(uint32_t jobs);
void serviceNet();
bool fetchWeather();
void sendHeartbeat();

// touch.ino
#if HAS_TOUCH
void initTouch();
void handleTouch(uint16_t tx, uint16_t ty);
#endif

// wifi_setup.ino
bool loadWiFiConfig();
void saveWiFiConfig(const char* ssid, const char* pass, const char* query);
void saveGeoIndex();
bool geocodeLocation(const char* query);
void startCaptivePortal();

// serial_cmd.ino
void checkSerialCmd();

// sd_config.ino
void loadConfig();
void writeCache(const char* payload);
String readCache();
void logFlight(const Flight& f);
void logUnknown(const char* type, const char* code, const char* context);

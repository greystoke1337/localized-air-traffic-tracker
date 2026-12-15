// ─── Network: proxy fetches for the SRV, TFC and WX pages ────────────────────
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <assert.h>
#include <time.h>

/* Static docs: each allocated once on first deserialise, then reused.
   Eliminates the per-call String + JsonDocument heap alloc/free cycle. */
static JsonDocument s_weather_doc;
static JsonDocument s_nearest_doc;
static JsonDocument s_server_doc;

static bool s_srv_fault   = false;
static bool s_srv_degraded = false;
static bool s_tfc_fault   = false;
static bool s_wx_fault    = false;
static char s_squawk[8]   = "";

static void updateMemo(void) {
    if (s_squawk[0]) {
        char m[24];
        snprintf(m, sizeof(m), "SQUAWK %s", s_squawk);
        lvgl_set_memo(m, ECAM_RED);
    } else if (s_srv_fault) lvgl_set_memo("PROXY UNREACHABLE", ECAM_AMBER);
    else if (s_srv_degraded) lvgl_set_memo("PROXY DEGRADED", ECAM_AMBER);
    else if (s_tfc_fault)   lvgl_set_memo("TRAFFIC DATA LOST", ECAM_AMBER);
    else if (s_wx_fault)    lvgl_set_memo("WEATHER DATA LOST", ECAM_AMBER);
    else                    lvgl_set_memo("", ECAM_GREEN);
}

/* GET https://PROXY_HOST<path> into body. Returns false on any failure. */
static bool proxyGet(const char *tag, const char *path, String &body) {
    assert(strlen(PROXY_HOST) > 0);
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    char url[160];
    snprintf(url, sizeof(url), "https://%s%s", PROXY_HOST, path);
    if (!http.begin(client, url)) return false;
    http.addHeader("User-Agent", "OverheadTracker-Delta/2.0");
    http.setConnectTimeout(4000);
    int code = http.GET();
    if (code != 200) { logTs(tag, "HTTP %d", code); http.end(); return false; }
    /* WiFiClientSecure::available() returns 0 between SSL records (4KB boundaries),
       which ArduinoJson misreads as EOF. Read the full body first, then parse. */
    body = http.getString();
    http.end();
    if (body.isEmpty()) { logTs(tag, "empty body"); return false; }
    return true;
}

static void localHHMM(char *out, size_t n) {
    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    if (tm_now.tm_year + 1900 < 2024) strlcpy(out, "--:--", n);
    else snprintf(out, n, "%02d:%02d", tm_now.tm_hour, tm_now.tm_min);
}

// ─── WX ──────────────────────────────────────────────────────────────────────

void fetchWeather(void) {
    char path[96];
    snprintf(path, sizeof(path), "/weather?lat=%.4f&lon=%.4f", HOME_LAT_DEFAULT, HOME_LON_DEFAULT);
    String body;
    bool ok = proxyGet("WX", path, body);
    if (ok && deserializeJson(s_weather_doc, body) != DeserializationError::Ok) {
        logTs("WX", "parse error");
        ok = false;
    }
    if (s_wx_fault != !ok) { s_wx_fault = !ok; updateMemo(); }
    if (!ok) return;

    float       temp  = s_weather_doc["temp"]             | 0.0f;
    float       feels = s_weather_doc["feels_like"]       | 0.0f;
    const char *cond  = s_weather_doc["condition"]        | "Unknown";
    float       wind  = s_weather_doc["wind_speed"]       | 0.0f;
    int         wdeg  = s_weather_doc["wind_dir"]         | 0;
    const char *wdir  = s_weather_doc["wind_cardinal"]    | "--";
    int         hum   = s_weather_doc["humidity"]         | 0;
    float       uv    = s_weather_doc["uv_index"]         | 0.0f;
    float       vis   = s_weather_doc["visibility_km"]    | 0.0f;
    float       rain  = s_weather_doc["precipitation_mm"] | 0.0f;
    const char *sr    = s_weather_doc["sunrise"]          | "--:--";
    const char *ss    = s_weather_doc["sunset"]           | "--:--";

    char s_temp[12], s_feels[12], s_cond[14], s_wind[16], s_hum[8], s_uv[8];
    char s_vis[12], s_rain[12], s_wdir[16], s_upd[8];
    snprintf(s_temp,  sizeof(s_temp),  "%.0f\xc2\xb0""C", temp);
    snprintf(s_feels, sizeof(s_feels), "%.0f\xc2\xb0""C", feels);
    strlcpy(s_cond, cond, sizeof(s_cond));
    for (char *p = s_cond; *p; p++) *p = toupper((unsigned char)*p);
    snprintf(s_wind,  sizeof(s_wind),  "%.0f %s", wind, wdir);
    snprintf(s_hum,   sizeof(s_hum),   "%d%%", hum);
    snprintf(s_uv,    sizeof(s_uv),    "%.0f", uv);
    snprintf(s_vis,   sizeof(s_vis),   "%.1f KM", vis);
    snprintf(s_rain,  sizeof(s_rain),  "%.1f MM", rain);
    snprintf(s_wdir,  sizeof(s_wdir),  "%03d\xc2\xb0 %s", wdeg, wdir);
    localHHMM(s_upd, sizeof(s_upd));

    uint32_t temp_c = (temp >= 35 || temp <= 2) ? ECAM_AMBER : ECAM_GREEN;
    lvgl_set_cell(PAGE_WX, VIEW_MAIN, 0, s_temp,  temp_c);
    lvgl_set_cell(PAGE_WX, VIEW_MAIN, 1, s_feels, ECAM_GREEN);
    lvgl_set_cell(PAGE_WX, VIEW_MAIN, 2, s_cond,  ECAM_GREEN);
    lvgl_set_cell(PAGE_WX, VIEW_MAIN, 3, s_wind,  wind >= 40 ? ECAM_AMBER : ECAM_GREEN);
    lvgl_set_cell(PAGE_WX, VIEW_MAIN, 4, s_hum,   ECAM_GREEN);
    lvgl_set_cell(PAGE_WX, VIEW_MAIN, 5, s_uv,    uv >= 8 ? ECAM_AMBER : ECAM_GREEN);
    lvgl_set_cell(PAGE_WX, VIEW_MAIN, 6, sr,      ECAM_GREEN);
    lvgl_set_cell(PAGE_WX, VIEW_MAIN, 7, ss,      ECAM_GREEN);
    lvgl_set_cell(PAGE_WX, VIEW_ALT,  0, s_vis,   vis < 5 ? ECAM_AMBER : ECAM_GREEN);
    lvgl_set_cell(PAGE_WX, VIEW_ALT,  1, s_rain,  ECAM_GREEN);
    lvgl_set_cell(PAGE_WX, VIEW_ALT,  2, s_wdir,  ECAM_GREEN);
    lvgl_set_cell(PAGE_WX, VIEW_ALT,  3, s_upd,   ECAM_WHITE);
    logTs("WX", "ok temp=%s cond=%s", s_temp, s_cond);
}

// ─── TFC ─────────────────────────────────────────────────────────────────────

static float haversine_km(float lat1, float lon1, float lat2, float lon2) {
    const float R = 6371.0f;
    float dlat = (lat2 - lat1) * (float)M_PI / 180.0f;
    float dlon = (lon2 - lon1) * (float)M_PI / 180.0f;
    float a = sinf(dlat / 2) * sinf(dlat / 2) +
              cosf(lat1 * (float)M_PI / 180.0f) * cosf(lat2 * (float)M_PI / 180.0f) *
              sinf(dlon / 2) * sinf(dlon / 2);
    return R * 2.0f * atan2f(sqrtf(a), sqrtf(1.0f - a));
}

/* Same phases as Echo's deriveStatus(), plus GROUND */
static const char *flightPhase(int alt, float gs, int vs, float dist) {
    if (gs < 30 || alt <= 0)          return "GROUND";
    if (dist < 2.0f && alt < 8000)    return "OVERHEAD";
    if (alt < 3000) {
        if (vs < -200) return "LANDING";
        if (vs >  200) return "TAKEOFF";
        if (vs <  -50) return "APPROACH";
    }
    if (vs < -100) return "DESCEND";
    if (vs >  100) return "CLIMBING";
    return "CRUISING";
}

static uint32_t phaseColor(const char *phase) {
    if (strcmp(phase, "OVERHEAD") == 0) return ECAM_MAGENTA;
    if (strcmp(phase, "GROUND") == 0)   return ECAM_GREY;
    return ECAM_GREEN;
}

static const char *airlineName(const char *cs) {
    if (!cs || !cs[0]) return "";
    for (int i = 0; i < AIRLINE_COUNT; i++)
        if (strncmp(cs, AIRLINES[i].prefix, 3) == 0) return AIRLINES[i].name;
    return "";
}

static const AircraftType *aircraftType(const char *code) {
    if (!code || !code[0]) return NULL;
    for (int i = 0; i < AIRCRAFT_TYPE_COUNT; i++)
        if (strcmp(AIRCRAFT_TYPES[i].code, code) == 0) return &AIRCRAFT_TYPES[i];
    return NULL;
}

static void formatAlt(int alt, char *buf, size_t n) {
    if (alt <= 0)          strlcpy(buf, "GND", n);
    else if (alt >= 10000) snprintf(buf, n, "FL%03d", alt / 100);
    else                   snprintf(buf, n, "%d", alt);
}

static bool isEmergencySquawk(const char *sq) {
    return strcmp(sq, "7500") == 0 || strcmp(sq, "7600") == 0 || strcmp(sq, "7700") == 0;
}

/* Fills out[] with up to LIST_ROWS aircraft sorted by distance (closest first),
   capped at MAX_AC_COUNT scanned. Returns how many were found. */
static int findClosest(JsonArray ac, JsonObject out[LIST_ROWS], float out_dist[LIST_ROWS]) {
    assert(out != NULL && out_dist != NULL);
    int found = 0;
    int count = 0;
    for (JsonObject a : ac) {
        if (++count > MAX_AC_COUNT) break;
        if (a["lat"].isNull() || a["lon"].isNull()) continue;
        const char *fl = a["flight"] | "";
        if (strncmp(fl, "SSM1", 4) == 0 || strncmp(fl, "SSM2", 4) == 0) continue;
        float d = haversine_km(HOME_LAT_DEFAULT, HOME_LON_DEFAULT,
                               a["lat"].as<float>(), a["lon"].as<float>());
        int pos = found < LIST_ROWS ? found : LIST_ROWS;
        while (pos > 0 && out_dist[pos - 1] > d) pos--;
        if (pos >= LIST_ROWS) continue;
        for (int i = (found < LIST_ROWS ? found : LIST_ROWS - 1); i > pos; i--) {
            out[i] = out[i - 1];
            out_dist[i] = out_dist[i - 1];
        }
        out[pos] = a;
        out_dist[pos] = d;
        if (found < LIST_ROWS) found++;
    }
    return found;
}

static void trimCallsign(char *s) {
    for (int i = strlen(s) - 1; i >= 0 && s[i] == ' '; i--) s[i] = '\0';
}

void fetchNearest(void) {
    char path[96];
    snprintf(path, sizeof(path), "/flights?lat=%.4f&lon=%.4f&radius=20",
             HOME_LAT_DEFAULT, HOME_LON_DEFAULT);
    String body;
    bool ok = proxyGet("NEAR", path, body);

    /* Build the field filter once and reuse it on every call */
    static JsonDocument s_filter_doc;
    static bool s_filter_ready = false;
    if (!s_filter_ready) {
        const char *fields[] = { "flight", "t", "r", "lat", "lon", "alt_baro", "gs",
                                 "baro_rate", "dep", "arr", "route", "squawk" };
        for (const char *f : fields) s_filter_doc["ac"][0][f] = true;
        s_filter_ready = true;
    }
    assert(s_filter_ready);

    if (ok) {
        DeserializationError err = deserializeJson(s_nearest_doc, body,
                DeserializationOption::Filter(s_filter_doc));
        if (err != DeserializationError::Ok) { logTs("NEAR", "parse error: %s", err.c_str()); ok = false; }
    }
    if (s_tfc_fault != !ok) { s_tfc_fault = !ok; updateMemo(); }
    if (!ok) return;

    JsonObject closest[LIST_ROWS];
    float dist[LIST_ROWS];
    int n = findClosest(s_nearest_doc["ac"], closest, dist);

    char new_squawk[8] = "";
    for (int i = 0; i < n; i++) {
        const char *sq = closest[i]["squawk"] | "";
        if (isEmergencySquawk(sq)) { strlcpy(new_squawk, sq, sizeof(new_squawk)); break; }
    }
    if (strcmp(new_squawk, s_squawk) != 0) {
        strlcpy(s_squawk, new_squawk, sizeof(s_squawk));
        updateMemo();
    }

    for (int r = 0; r < LIST_ROWS; r++) {
        if (r >= n) { lvgl_set_list_row(r, NULL, ECAM_GREEN); continue; }
        char c_call[12], c_type[8], c_alt[10], c_dist[12];
        strlcpy(c_call, closest[r]["flight"] | "--", sizeof(c_call));
        trimCallsign(c_call);
        strlcpy(c_type, closest[r]["t"] | "--", sizeof(c_type));
        int alt = closest[r]["alt_baro"] | 0;
        formatAlt(alt, c_alt, sizeof(c_alt));
        snprintf(c_dist, sizeof(c_dist), "%.1f KM", dist[r]);
        const char *phase = flightPhase(alt, closest[r]["gs"] | 0.0f, closest[r]["baro_rate"] | 0, dist[r]);
        const char *cols[LIST_COLS] = { c_call, c_type, c_alt, c_dist, phase };
        const char *sq = closest[r]["squawk"] | "";
        lvgl_set_list_row(r, cols, isEmergencySquawk(sq) ? ECAM_RED : ECAM_GREEN);
    }

    static char s_last_overhead[12] = "";
    lvgl_flight_t fv = {};

    if (n == 0) {
        fv.callsign = "NO TRAFFIC";
        fv.callsign_rgb = fv.phase_rgb = fv.squawk_rgb = fv.vs_rgb = fv.dist_rgb = ECAM_GREY;
        fv.route = fv.type_name = fv.reg = fv.phase = fv.alt = fv.gs = fv.dist = "--";
        fv.category = "TYPE";
        lvgl_set_flight(&fv);
        const char *none[LIST_COLS] = { "NO TRAFFIC", "", "", "", "" };
        lvgl_set_list_row(0, none, ECAM_GREY);
        s_last_overhead[0] = '\0';
        logTs("NEAR", "ok none");
        return;
    }

    JsonObject best = closest[0];
    const char *dep   = best["dep"]   | (const char *)NULL;
    const char *arr   = best["arr"]   | (const char *)NULL;
    const char *route = best["route"] | "";
    const char *sq    = best["squawk"] | "";
    int   alt = best["alt_baro"]  | 0;
    float gs  = best["gs"]        | 0.0f;
    int   vs  = best["baro_rate"] | 0;

    char s_call[12], s_reg[12], s_route[44], s_alt[10], s_vs[20], s_gs[8], s_dist[12], s_sqk[20];
    strlcpy(s_call, best["flight"] | "--", sizeof(s_call));
    trimCallsign(s_call);
    strlcpy(s_reg, best["r"] | "--", sizeof(s_reg));
    if (route[0])        strlcpy(s_route, route, sizeof(s_route));
    else if (dep && arr) snprintf(s_route, sizeof(s_route), "%s > %s", dep, arr);
    else                 strlcpy(s_route, "NO ROUTE DATA", sizeof(s_route));
    for (char *p = s_route; *p; p++) *p = toupper((unsigned char)*p);
    formatAlt(alt, s_alt, sizeof(s_alt));
    if (vs >= 50)       snprintf(s_vs, sizeof(s_vs), LV_SYMBOL_UP " %d FPM", vs);
    else if (vs <= -50) snprintf(s_vs, sizeof(s_vs), LV_SYMBOL_DOWN " %d FPM", -vs);
    else                strlcpy(s_vs, "LEVEL", sizeof(s_vs));
    snprintf(s_gs,   sizeof(s_gs),   "%.0f", gs);
    snprintf(s_dist, sizeof(s_dist), "%.1f KM", dist[0]);

    bool emerg = isEmergencySquawk(sq);
    if (!sq[0])                         s_sqk[0] = '\0';
    else if (strcmp(sq, "7700") == 0)   strlcpy(s_sqk, "MAYDAY 7700", sizeof(s_sqk));
    else if (strcmp(sq, "7600") == 0)   strlcpy(s_sqk, "NORDO 7600", sizeof(s_sqk));
    else if (strcmp(sq, "7500") == 0)   strlcpy(s_sqk, "HIJACK 7500", sizeof(s_sqk));
    else                                snprintf(s_sqk, sizeof(s_sqk), "SQK %s", sq);

    const AircraftType *at = aircraftType(best["t"] | "");
    const char *phase = flightPhase(alt, gs, vs, dist[0]);

    fv.callsign     = s_call;
    fv.airline      = emerg ? "EMERGENCY" : airlineName(s_call);
    fv.category     = at ? at->cat : "TYPE";
    fv.type_name    = at ? at->name : (best["t"] | "--");
    fv.reg          = s_reg;
    fv.route        = s_route;
    fv.phase        = phase;
    fv.squawk       = s_sqk;
    fv.alt          = s_alt;
    fv.vs           = s_vs;
    fv.gs           = s_gs;
    fv.dist         = s_dist;
    fv.callsign_rgb = emerg ? ECAM_RED : ECAM_GREEN;
    fv.phase_rgb    = phaseColor(phase);
    fv.squawk_rgb   = emerg ? ECAM_RED : ECAM_GREEN;
    fv.vs_rgb       = ECAM_GREEN;
    fv.dist_rgb     = dist[0] < 2.0f ? ECAM_MAGENTA : ECAM_GREEN;
    lvgl_set_flight(&fv);

    /* ECAM-style auto page call: a new aircraft overhead or an emergency brings up TFC */
    bool overhead = strcmp(phase, "OVERHEAD") == 0;
    if ((overhead || emerg) && strcmp(s_call, s_last_overhead) != 0) {
        strlcpy(s_last_overhead, s_call, sizeof(s_last_overhead));
        lvgl_auto_call(PAGE_TFC, AUTO_CALL_HOLD_MS);
        logTs("NEAR", "auto call %s %s", s_call, phase);
    } else if (!overhead && !emerg) {
        s_last_overhead[0] = '\0';
    }

    logTs("NEAR", "ok n=%d call=%s dist=%s phase=%s", n, s_call, s_dist, phase);
}

// ─── SRV ─────────────────────────────────────────────────────────────────────

void fetchServer(void) {
    String body;
    bool ok = proxyGet("SRV", "/stats", body);
    if (ok) {
        DeserializationError err = deserializeJson(s_server_doc, body);
        if (err != DeserializationError::Ok) { logTs("SRV", "parse error: %s", err.c_str()); ok = false; }
    }
    if (!ok) {
        if (!s_srv_fault) { s_srv_fault = true; updateMemo(); }
        lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 0, "FAULT", ECAM_RED);
        return;
    }

    JsonDocument &d = s_server_doc;
    int   err_1h  = d["errorsLastHour"] | 0;
    int   resp_ms = d["avgResponseMs"]  | 0;
    int   mem_mb  = d["memoryMB"]       | 0;
    float cpu     = d["cpuPercent"]     | 0.0f;

    uint16_t trend[TREND_POINTS] = {};
    JsonArray rpm = d["requestsPerMinute"];
    int i = 0;
    for (JsonVariant v : rpm) {
        if (i >= TREND_POINTS) break;
        trend[i++] = v.as<uint16_t>();
    }
    /* Last bucket is the minute in progress, so report the last complete one */
    int req_min = TREND_POINTS >= 2 ? trend[TREND_POINTS - 2] : 0;

    bool degraded = resp_ms > SRV_SLOW_MS || err_1h > SRV_ERR_1H_MAX;
    if (s_srv_fault || s_srv_degraded != degraded) {
        s_srv_fault    = false;
        s_srv_degraded = degraded;
        updateMemo();
    }

    char s_reqm[12], s_err[12], s_resp[16], s_mem[16], s_cpu[12];
    char s_vis[12], s_new[12], s_routes[12], s_clients[12];
    snprintf(s_reqm,    sizeof(s_reqm),    "%d", req_min);
    snprintf(s_err,     sizeof(s_err),     "%d", err_1h);
    snprintf(s_resp,    sizeof(s_resp),    "%d MS", resp_ms);
    snprintf(s_mem,     sizeof(s_mem),     "%d MB", mem_mb);
    snprintf(s_cpu,     sizeof(s_cpu),     "%.1f%%", cpu);
    snprintf(s_vis,     sizeof(s_vis),     "%d", (int)(d["uniqueVisitorsToday"] | 0));
    snprintf(s_new,     sizeof(s_new),     "%d", (int)(d["newRoutesToday"]      | 0));
    snprintf(s_routes,  sizeof(s_routes),  "%d", (int)(d["knownRoutes"]         | 0));
    snprintf(s_clients, sizeof(s_clients), "%d", (int)(d["uniqueClients"]       | 0));

    lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 0, degraded ? "DEGRADED" : "NORM", degraded ? ECAM_AMBER : ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 1, d["uptime"] | "--", ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 2, s_reqm, ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 3, d["cacheHitRate"] | "--", ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 4, s_err,  err_1h > SRV_ERR_1H_MAX ? ECAM_AMBER : ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 5, s_resp, resp_ms > SRV_SLOW_MS ? ECAM_AMBER : ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 6, s_mem,  ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 7, s_cpu,  cpu > 80.0f ? ECAM_AMBER : ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_ALT,  0, s_vis,     ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_ALT,  1, s_new,     ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_ALT,  2, s_routes,  ECAM_GREEN);
    lvgl_set_cell(PAGE_SRV, VIEW_ALT,  3, s_clients, ECAM_GREEN);
    lvgl_set_trend(trend);

    logTs("SRV", "ok req/min=%d resp=%dms mem=%dMB cpu=%.1f%% err1h=%d", req_min, resp_ms, mem_mb, cpu, err_1h);
}

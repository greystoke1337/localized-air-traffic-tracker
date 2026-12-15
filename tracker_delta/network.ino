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
static bool s_tfc_fault   = false;
static bool s_wx_fault    = false;
static char s_squawk[8]   = "";

static void updateMemo(void) {
    if (s_squawk[0]) {
        char m[24];
        snprintf(m, sizeof(m), "SQUAWK %s", s_squawk);
        lvgl_set_memo(m, ECAM_RED);
    } else if (s_srv_fault) lvgl_set_memo("PROXY UNREACHABLE", ECAM_AMBER);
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

static const char *flightPhase(int alt, float gs, int baro_rate) {
    if (gs < 30)                        return "GROUND";
    if (alt < 1500 && baro_rate > 300)  return "TAKING OFF";
    if (alt < 3000 && baro_rate < -300) return "LANDING";
    if (baro_rate > 256)                return "CLIMBING";
    if (baro_rate < -256)               return "DESCENDING";
    return "CRUISING";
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
                                 "baro_rate", "dep", "arr", "squawk" };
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
        snprintf(c_alt,  sizeof(c_alt),  "%d", alt);
        snprintf(c_dist, sizeof(c_dist), "%.1f KM", dist[r]);
        const char *phase = flightPhase(alt, closest[r]["gs"] | 0.0f, closest[r]["baro_rate"] | 0);
        const char *cols[LIST_COLS] = { c_call, c_type, c_alt, c_dist, phase };
        const char *sq = closest[r]["squawk"] | "";
        lvgl_set_list_row(r, cols, isEmergencySquawk(sq) ? ECAM_RED : ECAM_GREEN);
    }

    if (n == 0) {
        for (int i = 0; i < GRID_CELLS; i++)
            lvgl_set_cell(PAGE_TFC, VIEW_MAIN, i, i == 0 ? "NO TRAFFIC" : "--", ECAM_GREY);
        const char *none[LIST_COLS] = { "NO TRAFFIC", "", "", "", "" };
        lvgl_set_list_row(0, none, ECAM_GREY);
        logTs("NEAR", "ok none");
        return;
    }

    JsonObject best = closest[0];
    const char *dep = best["dep"] | (const char *)NULL;
    const char *arr = best["arr"] | (const char *)NULL;
    int   alt       = best["alt_baro"]  | 0;
    float gs        = best["gs"]        | 0.0f;
    int   baro_rate = best["baro_rate"] | 0;
    const char *sq  = best["squawk"]    | "";

    char s_call[12], s_type[8], s_reg[12], s_route[16], s_alt[10], s_gs[8], s_dist[12];
    strlcpy(s_call, best["flight"] | "--", sizeof(s_call));
    trimCallsign(s_call);
    strlcpy(s_type, best["t"] | "--", sizeof(s_type));
    strlcpy(s_reg,  best["r"] | "--", sizeof(s_reg));
    if (dep && arr) snprintf(s_route, sizeof(s_route), "%s-%s", dep, arr);
    else            strlcpy(s_route, "--", sizeof(s_route));
    snprintf(s_alt,  sizeof(s_alt),  "%d", alt);
    snprintf(s_gs,   sizeof(s_gs),   "%.0f", gs);
    snprintf(s_dist, sizeof(s_dist), "%.1f KM", dist[0]);
    const char *phase = flightPhase(alt, gs, baro_rate);

    lvgl_set_cell(PAGE_TFC, VIEW_MAIN, 0, s_call,  isEmergencySquawk(sq) ? ECAM_RED : ECAM_GREEN);
    lvgl_set_cell(PAGE_TFC, VIEW_MAIN, 1, s_type,  ECAM_GREEN);
    lvgl_set_cell(PAGE_TFC, VIEW_MAIN, 2, s_reg,   ECAM_GREEN);
    lvgl_set_cell(PAGE_TFC, VIEW_MAIN, 3, s_route, ECAM_GREEN);
    lvgl_set_cell(PAGE_TFC, VIEW_MAIN, 4, s_alt,   ECAM_GREEN);
    lvgl_set_cell(PAGE_TFC, VIEW_MAIN, 5, s_gs,    ECAM_GREEN);
    lvgl_set_cell(PAGE_TFC, VIEW_MAIN, 6, s_dist,  dist[0] < 2.0f ? ECAM_MAGENTA : ECAM_GREEN);
    lvgl_set_cell(PAGE_TFC, VIEW_MAIN, 7, phase,   strcmp(phase, "GROUND") == 0 ? ECAM_GREY : ECAM_GREEN);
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
    if (s_srv_fault != !ok) { s_srv_fault = !ok; updateMemo(); }
    if (!ok) {
        lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 0, "FAULT", ECAM_RED);
        return;
    }

    JsonDocument &d = s_server_doc;
    int err_1h = d["errorsLastHour"] | 0;
    char v[VIEW_COUNT][GRID_CELLS][20];
    strlcpy(v[0][0], "NORM", sizeof(v[0][0]));
    strlcpy(v[0][1], d["uptime"] | "--", sizeof(v[0][1]));
    snprintf(v[0][2], sizeof(v[0][2]), "%ld", (long)(d["totalRequests"] | 0L));
    strlcpy(v[0][3], d["cacheHitRate"] | "--", sizeof(v[0][3]));
    snprintf(v[0][4], sizeof(v[0][4]), "%d", err_1h);
    snprintf(v[0][5], sizeof(v[0][5]), "%d", (int)(d["uniqueVisitorsToday"] | 0));
    snprintf(v[0][6], sizeof(v[0][6]), "%d", (int)(d["knownRoutes"] | 0));
    snprintf(v[0][7], sizeof(v[0][7]), "%d", (int)(d["uniqueClients"] | 0));

    snprintf(v[1][0], sizeof(v[1][0]), "%d", (int)(d["newRoutesToday"] | 0));
    snprintf(v[1][1], sizeof(v[1][1]), "%d", (int)(d["cacheEntries"] | 0));
    snprintf(v[1][2], sizeof(v[1][2]), "%d", (int)(d["routeCacheEntries"] | 0));
    snprintf(v[1][3], sizeof(v[1][3]), "%d", (int)(d["airportCacheEntries"] | 0));
    snprintf(v[1][4], sizeof(v[1][4]), "%d", (int)(d["activeUpstream"] | 0));
    snprintf(v[1][5], sizeof(v[1][5]), "%d", (int)(d["activeRoutes"] | 0));
    snprintf(v[1][6], sizeof(v[1][6]), "%d", (int)(d["inFlightKeys"] | 0));
    snprintf(v[1][7], sizeof(v[1][7]), "%ld", (long)(d["errors"] | 0L));

    for (int view = 0; view < VIEW_COUNT; view++)
        for (int i = 0; i < GRID_CELLS; i++)
            lvgl_set_cell(PAGE_SRV, view, i, v[view][i], ECAM_GREEN);
    if (err_1h > 0) lvgl_set_cell(PAGE_SRV, VIEW_MAIN, 4, v[0][4], ECAM_AMBER);

    logTs("SRV", "ok up=%s reqs=%s err1h=%d", v[0][1], v[0][2], err_1h);
}

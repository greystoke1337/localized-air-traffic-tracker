// ─── Network: all HTTP fetching and JSON parsing ────────

// ─── Root CA (ISRG Root X1 / Let's Encrypt) — shared by adsb.lol + airplanes.live ──
static const char LETSENCRYPT_ROOT_CA[] PROGMEM = R"EOF(
-----BEGIN CERTIFICATE-----
MIIFazCCA1OgAwIBAgIRAIIQz7DSQONZRGPgu2OCiwAwDQYJKoZIhvcNAQELBQAw
TzELMAkGA1UEBhMCVVMxKTAnBgNVBAoTIEludGVybmV0IFNlY3VyaXR5IFJlc2Vh
cmNoIEdyb3VwMRUwEwYDVQQDEwxJU1JHIFJvb3QgWDEwHhcNMTUwNjA0MTEwNDM4
WhcNMzUwNjA0MTEwNDM4WjBPMQswCQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJu
ZXQgU2VjdXJpdHkgUmVzZWFyY2ggR3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBY
MTCCAiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoBggIBAK3oJHP0FDfzm54rVygc
h77ct984kIxuPOZXoHj3dcKi/vVqbvYATyjb3miGbESTtrFj/RQSa78f0uoxmyF+
0TM8ukj13Xnfs7j/EvEhmkvBioZxaUpmZmyPfjxwv60pIgbz5MDmgK7iS4+3mX6U
A5/TR5d8mUgjU+g4rk8Kb4Mu0UlXjIB0ttov0DiNewNwIRt18jA8+o+u3dpjq+sW
T8KOEUt+zwvo/7V3LvSye0rgTBIlDHCNAymg4VMk7BPZ7hm/ELNKjD+Jo2FR3qyH
B5T0Y3HsLuJvW5iB4YlcNHlsdu87kGJ55tukmi8mxdAQ4Q7e2RCOFvu396j3x+UC
B5iPNgiV5+I3lg02dZ77DnKxHZu8A/lJBdiB3QW0KtZB6awBdpUKD9jf1b0SHzUv
KBds0pjBqAlkd25HN7rOrFleaJ1/ctaJxQZBKT5ZPt0m9STJEadao0xAH0ahmbWn
OlFuhjuefXKnEgV4We0+UXgVCwOPjdAvBbI+e0ocS3MFEvzG6uBQE3xDk3SzynTn
jh8BCNAw1FtxNrQHusEwMFxIt4I7mKZ9YIqioymCzLq9gwQbooMDQaHWBfEbwrbw
qHyGO0aoSCqI3Haadr8faqU9GY/rOPNk3sgrDQoo//fb4hVC1CLQJ13hef4Y53CI
rU7m2Ys6xt0nUW7/vGT1M0NPAgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNV
HRMBAf8EBTADAQH/MB0GA1UdDgQWBBR5tFnme7bl5AFzgAiIyBpY9umbbjANBgkq
hkiG9w0BAQsFAAOCAgEAVR9YqbyyqFDQDLHYGmkgJykIrGF1XIpu+ILlaS/V9lZL
ubhzEFnTIZd+50xx+7LSYK05qAvqFyFWhfFQDlnrzuBZ6brJFe+GnY+EgPbk6ZGQ
3BebYhtF8GaV0nxvwuo77x/Py9auJ/GpsMiu/X1+mvoiBOv/2X/qkSsisRcOj/KK
NFtY2PwByVS5uCbMiogziUwthDyC3+6WVwW6LLv3xLfHTjuCvjHIInNzktHCgKQ5
ORAzI4JMPJ+GslWYHb4phowim57iaztXOoJwTdwJx4nLCgdNbOhdjsnvzqvHu7Ur
TkXWStAmzOVyyghqpZXjFaH3pO3JLF+l+/+sKAIuvtd7u+Nxe5AW0wdeRlN8NwdC
jNPElpzVmbUq4JUagEiuTDkHzsxHpFKVK7q4+63SM1N95R1NbdWhscdCb+ZAJzVc
oyi3B43njTOQ5yOf+1CceWxG1bQVs5ZufpsMljq4Ui0/1lvh+wjChP4kqKOJ2qxq
4RgqsahDYVvTH9w7jXbyLeiNdd8XM2w9U/t7y0Ff/9yi0GE44Za4rF2LN9d11TPA
mRGunUHBcnWEvgJBQl9nJEiU0Zsnvgc/ubhPgXRR4Xq37Z0j4r7g1SgEEzwxA57d
emyPxgcYxn/eR44/KJ4EBs+lVDR3veyJm+kXQ99b21/+jh5Xos1AnX5iItreGCc=
-----END CERTIFICATE-----
)EOF";

// ─── Static buffer for proxy payload (avoids heap alloc) ─
static char s_proxyBuf[PROXY_BUF_SIZE];

static void buildFilter(StaticJsonDocument<512>& filter) {
  JsonObject af = filter["ac"].createNestedObject();
  af["flight"] = af["r"] = af["t"] = af["lat"] = af["lon"] =
  af["alt_baro"] = af["gs"] = af["baro_rate"] = af["track"] =
  af["squawk"] = af["route"] = af["dep"] = af["arr"] = true;
}

// ─── Parse a char-array payload (proxy or cache) ─────────
static int parsePayload(const char* payload, int len) {
  StaticJsonDocument<512> filter;
  buildFilter(filter);
  g_jsonDoc.clear();
  esp_task_wdt_reset();
  Serial.printf("[MEM] Before JSON parse: %d free\n", ESP.getFreeHeap());
  DeserializationError err = deserializeJson(g_jsonDoc, payload, len,
                                             DeserializationOption::Filter(filter));
  Serial.printf("[MEM] After JSON parse: %d free\n", ESP.getFreeHeap());
  esp_task_wdt_reset();
  if (err) { Serial.printf("JSON parse error: %s\n", err.c_str()); return -1; }
  int result = extractFlights(g_jsonDoc);
  g_jsonDoc.clear();
  return result;
}

// ─── Fetch: read proxy body into buf, return length or -1 ─
// ?limit keeps the body small (~10 KB for 25 aircraft). The body is read in
// a polling loop with its own deadline: parsing straight off the TLS stream
// hit IncompleteInput on every fetch on the device.
static int fetchFromProxy(char* buf, int maxLen) {
  if (!wifiOk()) { Serial.println("[PROXY] WiFi not connected"); return -1; }
  unsigned long t0 = millis();
  WiFiClientSecure tcp;
  tcp.setInsecure();
  tcp.setTimeout(8000);
  esp_task_wdt_reset();
  if (!tcp.connect(PROXY_HOST, PROXY_PORT, 5000)) {
    Serial.printf("[PROXY] Connect failed (%lu ms)\n", millis() - t0);
    return -1;
  }
  esp_task_wdt_reset();
  char url[180];
  snprintf(url, sizeof(url), "https://%s/flights?lat=%.4f&lon=%.4f&radius=%d&limit=%d",
           PROXY_HOST, HOME_LAT, HOME_LON, apiRadiusNm(), PROXY_FLIGHT_LIMIT);
  HTTPClient http;
  http.useHTTP10(true);  // no chunked encoding, so the body is plain JSON
  http.begin(tcp, url);
  http.setTimeout(12000);
  int code = http.GET();
  esp_task_wdt_reset();
  if (code != 200) {
    http.end();
    Serial.printf("[PROXY] HTTP %d (%lu ms)\n", code, millis() - t0);
    return -1;
  }
  int size = http.getSize();
  if (size >= maxLen) {
    http.end();
    Serial.printf("[PROXY] Body too large: %d B (buf %d)\n", size, maxLen);
    return -1;
  }
  WiFiClient* stream = http.getStreamPtr();
  int pos = 0;
  unsigned long deadline = millis() + PROXY_READ_TIMEOUT_MS;
  while (pos < maxLen - 1 && millis() < deadline) {
    if (size > 0 && pos >= size) break;
    int avail = stream->available();
    if (avail > 0) {
      pos += stream->read((uint8_t*)buf + pos, min(avail, maxLen - 1 - pos));
      deadline = millis() + PROXY_READ_TIMEOUT_MS;
    } else if (!stream->connected()) {
      break;
    } else {
      delay(5);
    }
    esp_task_wdt_reset();
  }
  buf[pos] = 0;
  http.end();
  esp_task_wdt_reset();
  if (pos == 0 || (size > 0 && pos < size)) {
    Serial.printf("[PROXY] Short read %d/%d B (%lu ms)\n", pos, size, millis() - t0);
    return -1;
  }
  Serial.printf("[PROXY] OK %d B (%lu ms)\n", pos, millis() - t0);
  return pos;
}

// ─── Stream helpers (direct API + local feed) ─────────
// Wait for the next byte instead of treating an empty buffer as the end:
// bodies arrive in TCP segments, and a token split across two used to be cut.
static int peekByte(WiFiClient* s, unsigned long deadline) {
  while (!s->available()) {
    if (!s->connected() || millis() >= deadline) return -1;
    delay(1);
  }
  return s->peek();
}

static int nextByte(WiFiClient* s, unsigned long deadline) {
  return peekByte(s, deadline) == -1 ? -1 : s->read();
}

static bool readQuotedString(WiFiClient* s, char* buf, int maxLen, unsigned long deadline) {
  int i = 0;
  int c;
  while ((c = nextByte(s, deadline)) != -1) {
    if (c == '"') { buf[i] = 0; return true; }
    if (c == '\\') { if (nextByte(s, deadline) == -1) break; continue; }
    if (i < maxLen - 1) buf[i++] = (char)c;
  }
  buf[i] = 0;
  return false;
}

static int readNumber(WiFiClient* s, char* buf, int maxLen, unsigned long deadline) {
  int i = 0;
  int c;
  while ((c = peekByte(s, deadline)) == ' ' || c == '\n' || c == '\r') s->read();
  while (i < maxLen - 1) {
    c = peekByte(s, deadline);
    if (c == -1 || c == ',' || c == '}' || c == ']' || c == ' ') break;
    buf[i++] = (char)s->read();
  }
  buf[i] = 0;
  return i;
}

// ─── Apply one key-value pair to aircraft accumulator ────
static void applyKV(AircraftState& ac, const char* key, const char* val) {
  if      (strcmp(key,"flight")==0)               strlcpy(ac.callsign, val, sizeof(ac.callsign));
  else if (strcmp(key,"r")==0)                    strlcpy(ac.reg,      val, sizeof(ac.reg));
  else if (strcmp(key,"t")==0)                    strlcpy(ac.type,     val, sizeof(ac.type));
  else if (strcmp(key,"squawk")==0)               strlcpy(ac.squawk,   val, sizeof(ac.squawk));
  else if (strcmp(key,"dep")==0)                  strlcpy(ac.dep,      val, sizeof(ac.dep));
  else if (strcmp(key,"arr")==0)                  strlcpy(ac.arr,      val, sizeof(ac.arr));
  else if (strcmp(key,"orig_iata")==0 && !ac.dep[0]) strlcpy(ac.dep,  val, sizeof(ac.dep));
  else if (strcmp(key,"dest_iata")==0 && !ac.arr[0]) strlcpy(ac.arr,  val, sizeof(ac.arr));
  else if (strcmp(key,"lat")==0)       ac.lat   = atof(val);
  else if (strcmp(key,"lon")==0)       ac.lon   = atof(val);
  else if (strcmp(key,"alt_baro")==0)  ac.alt   = atoi(val);  // "ground" -> 0
  else if (strcmp(key,"gs")==0)        ac.speed = (int)atof(val);
  else if (strcmp(key,"baro_rate")==0) { ac.vs = atoi(val); ac.hasBaroRate = true; }
  else if (strcmp(key,"geom_rate")==0 && !ac.hasBaroRate) ac.vs = atoi(val);
  else if (strcmp(key,"track")==0)     ac.track = (int)atof(val);
  else if (strcmp(key,"seen_pos")==0)  ac.seenPos = atof(val);
}

// ─── Validate accumulator and keep the 20 closest in newFlights[] ─
static void commitAircraft(AircraftState& ac, int& newCount) {
  if (ac.alt < ALT_FLOOR_FT || ac.lat == 0.0f) return;
  if (ac.seenPos > MAX_SEEN_POS_SECS) return;
  float dist = haversineKm(HOME_LAT, HOME_LON, ac.lat, ac.lon);
  if (dist > GEOFENCE_KM) return;
  int slot = newCount;
  if (newCount >= 20) {
    slot = 0;
    for (int i = 1; i < 20; i++) if (newFlights[i].dist > newFlights[slot].dist) slot = i;
    if (dist >= newFlights[slot].dist) return;
  }
  Flight& f = newFlights[slot];
  memset(&f, 0, sizeof(Flight));
  strlcpy(f.callsign, ac.callsign, sizeof(f.callsign));
  for (int i = strlen(f.callsign)-1; i >= 0 && f.callsign[i] == ' '; i--) f.callsign[i] = 0;
  strlcpy(f.reg,    ac.reg,    sizeof(f.reg));
  strlcpy(f.type,   ac.type,   sizeof(f.type));
  strlcpy(f.squawk, ac.squawk[0] ? ac.squawk : "----", sizeof(f.squawk));
  strlcpy(f.dep, ac.dep, sizeof(f.dep));
  strlcpy(f.arr, ac.arr, sizeof(f.arr));
  if (ac.dep[0] || ac.arr[0]) {
    snprintf(f.route, sizeof(f.route), "%s > %s",
             ac.dep[0] ? ac.dep : "?", ac.arr[0] ? ac.arr : "?");
  }
  f.lat=ac.lat; f.lon=ac.lon; f.alt=ac.alt;
  f.speed=ac.speed; f.vs=ac.vs; f.track=ac.track; f.dist=dist;
  f.status = deriveStatus(ac.alt, ac.vs, dist);
  toUpperStr(f.callsign);
  toUpperStr(f.reg);
  toUpperStr(f.type);
  if (slot == newCount) newCount++;
}

// ─── Zero-allocation scanner for {"ac"|"aircraft":[{...},...]} bodies ─
// Aircraft objects sit at depth 2. Returns aircraft kept, or -1 if the body
// never closed (timeout / dropped connection).
static int scanAircraftStream(WiFiClient* s, unsigned long timeoutMs, const char* tag) {
  int newCount = 0;
  int depth = 0;
  bool started = false, complete = false;
  AircraftState ac = {};
  char key[16] = "", val[32] = "";
  unsigned long deadline = millis() + timeoutMs;
  unsigned long lastWdt  = millis();
  while (true) {
    if (millis() - lastWdt > 2000) { esp_task_wdt_reset(); lastWdt = millis(); }
    int c = nextByte(s, deadline);
    if (c == -1) break;
    if (c == '"' && depth == 2) {
      readQuotedString(s, key, sizeof(key), deadline);
      int p;
      while ((p = peekByte(s, deadline)) != -1 && p != ':' && p != '"') s->read();
      if (p == ':') s->read();
      while ((p = peekByte(s, deadline)) == ' ' || p == '\t') s->read();
      if (p == '"') {
        s->read(); readQuotedString(s, val, sizeof(val), deadline); applyKV(ac, key, val);
      } else if (p == '-' || (p >= '0' && p <= '9')) {
        readNumber(s, val, sizeof(val), deadline); applyKV(ac, key, val);
      }
      key[0] = 0;
      continue;
    }
    if (c == '{') {
      depth++;
      started = true;
      if (depth == 2) { ac = {}; }
    } else if (c == '}') {
      if (depth == 2) commitAircraft(ac, newCount);
      if (depth > 0) depth--;
      if (started && depth == 0) { complete = true; break; }
    }
  }
  if (!complete) {
    Serial.printf("[%s] Body incomplete (%s)\n", tag, millis() >= deadline ? "timeout" : "closed");
    return -1;
  }
  sortFlightsByDist(newFlights, newCount);
  return newCount;
}

// ─── Try each direct API endpoint; return true on 200 ────
static bool connectDirectAPI(HTTPClient& http, WiFiClientSecure& tlsClient) {
  int radius = apiRadiusNm();
  const char* apiNames[] = { "adsb.lol", "airplanes.live" };
  char urls[2][160];
  snprintf(urls[0], sizeof(urls[0]),
           "https://api.adsb.lol/v2/point/%.4f/%.4f/%d", HOME_LAT, HOME_LON, radius);
  snprintf(urls[1], sizeof(urls[1]),
           "https://api.airplanes.live/v2/point/%.4f/%.4f/%d", HOME_LAT, HOME_LON, radius);
  for (int i = 0; i < 2; i++) {
    Serial.printf("[DIRECT] Trying %s...\n", apiNames[i]);
    http.useHTTP10(true);
    http.begin(tlsClient, urls[i]);
    http.setTimeout(DIRECT_API_TIMEOUT);
    int code = http.GET();
    if (code == 200) { Serial.printf("[DIRECT] %s OK\n", apiNames[i]); return true; }
    http.end();
    Serial.printf("[DIRECT] %s failed (%d)\n", apiNames[i], code);
  }
  return false;
}

// ─── Fetch: direct API — zero-allocation stream scanner ──
int fetchAndParseDirectAPI() {
  if (!wifiOk()) { Serial.println("[DIRECT] WiFi not connected"); return -1; }
  int freeHeap = ESP.getFreeHeap();
  if (freeHeap < DIRECT_API_MIN_HEAP) {
    Serial.printf("[DIRECT] Insufficient heap (%d), skipping\n", freeHeap);
    return -1;
  }
  if (directApiFailCount > 0 && millis() < directApiNextRetryMs) {
    Serial.printf("[DIRECT] Backoff active, %lu ms remaining\n",
                  directApiNextRetryMs - millis());
    return -1;
  }
  HTTPClient http;
  WiFiClientSecure tlsClient;
  tlsClient.setCACert(LETSENCRYPT_ROOT_CA);
  tlsClient.setTimeout(DIRECT_API_TIMEOUT / 1000);
  if (!connectDirectAPI(http, tlsClient)) {
    directApiFailCount++;
    unsigned long backoffMs = min(120000UL, 15000UL * (1UL << min(directApiFailCount - 1, 3)));
    directApiNextRetryMs = millis() + backoffMs;
    Serial.printf("[DIRECT] All APIs failed, backoff %lu ms (fail #%d)\n",
                  backoffMs, directApiFailCount);
    return -1;
  }
  directApiFailCount = 0;
  Serial.printf("[MEM] Direct stream scan start: %d free\n", ESP.getFreeHeap());

  WiFiClient* s = http.getStreamPtr();
  if (!s) { Serial.println("[DIRECT] Null stream"); http.end(); return -1; }
  int newCount = scanAircraftStream(s, DIRECT_API_TIMEOUT, "DIRECT");
  http.end();
  Serial.printf("[MEM] Direct scan done: %d free, found %d\n", ESP.getFreeHeap(), newCount);
  return newCount;
}

// ─── Fetch: home receiver (readsb/tar1090) over plain HTTP on the LAN ─
// No TLS, so this takes well under a second instead of 7-8 s. The Pi is
// found by mDNS, with an optional fixed-IP fallback (LOCAL_FEED_IP in
// secrets.h). Failures back off so a dead Pi costs at most one short
// connect attempt every few minutes.
static IPAddress     s_localIp;
static int           s_localFails   = 0;
static unsigned long s_localRetryMs = 0;

static bool localFeedReady() {
  return LOCAL_FEED_ENABLED && (s_localFails == 0 || millis() >= s_localRetryMs);
}

static void localFeedFailed(const char* why) {
  s_localIp = IPAddress();
  s_localFails++;
  unsigned long backoffMs = min(LOCAL_BACKOFF_MAX_MS, 30000UL * (1UL << min(s_localFails - 1, 4)));
  s_localRetryMs = millis() + backoffMs;
  Serial.printf("[LOCAL] %s, retry in %lu s (fail #%d)\n", why, backoffMs / 1000, s_localFails);
}

static bool resolveLocalFeed() {
  if ((uint32_t)s_localIp != 0) return true;
  IPAddress ip = MDNS.queryHost(LOCAL_FEED_MDNS, LOCAL_MDNS_TIMEOUT_MS);
  if ((uint32_t)ip != 0) { s_localIp = ip; return true; }
#ifdef LOCAL_FEED_IP
  Serial.println("[LOCAL] mDNS lookup failed, using LOCAL_FEED_IP");
  return s_localIp.fromString(LOCAL_FEED_IP);
#else
  return false;
#endif
}

static int fetchFromLocal() {
  unsigned long t0 = millis();
  esp_task_wdt_reset();
  if (!resolveLocalFeed()) { localFeedFailed("mDNS lookup failed"); return -1; }
  WiFiClient tcp;
  if (!tcp.connect(s_localIp, LOCAL_FEED_PORT, LOCAL_CONNECT_MS)) {
    localFeedFailed("Connect failed");
    return -1;
  }
  char url[96];
  snprintf(url, sizeof(url), "http://%s:%d%s",
           s_localIp.toString().c_str(), LOCAL_FEED_PORT, LOCAL_FEED_PATH);
  HTTPClient http;
  http.useHTTP10(true);
  http.begin(tcp, url);
  http.setTimeout(LOCAL_CONNECT_MS * 2);
  int code = http.GET();
  esp_task_wdt_reset();
  if (code != 200) {
    http.end();
    char why[24];
    snprintf(why, sizeof(why), "HTTP %d", code);
    localFeedFailed(why);
    return -1;
  }
  int n = scanAircraftStream(http.getStreamPtr(), LOCAL_READ_TIMEOUT_MS, "LOCAL");
  int size = http.getSize();
  http.end();
  esp_task_wdt_reset();
  if (n < 0) { localFeedFailed("Bad body"); return -1; }
  if (s_localFails) Serial.println("[LOCAL] Receiver back online");
  s_localFails = 0;
  Serial.printf("[LOCAL] OK %d B, %d in fence (%lu ms)\n", size, n, millis() - t0);
  return n;
}

// ─── Route cache: proxy enrichment applied to local-feed flights ─
// The receiver has no routes (and no reg/type unless tar1090's database is
// on), so these come from a proxy fetch every ROUTE_REFRESH_MS and are
// remembered by callsign.
struct RouteEntry { char callsign[12]; char route[40]; char dep[6]; char arr[6];
                    char reg[12]; char type[8]; unsigned long seen; };
static RouteEntry    s_routes[ROUTE_CACHE_SIZE];
static unsigned long s_lastProxyMs = 0;

static void rememberRoutes(const Flight* f, int n) {
  for (int i = 0; i < n; i++) {
    if (!f[i].callsign[0] || !(f[i].route[0] || f[i].reg[0] || f[i].type[0])) continue;
    int slot = 0;
    for (int j = 0; j < ROUTE_CACHE_SIZE; j++) {
      if (strcmp(s_routes[j].callsign, f[i].callsign) == 0) { slot = j; break; }
      if (s_routes[j].seen < s_routes[slot].seen) slot = j;
    }
    RouteEntry& r = s_routes[slot];
    strlcpy(r.callsign, f[i].callsign, sizeof(r.callsign));
    strlcpy(r.route,    f[i].route,    sizeof(r.route));
    strlcpy(r.dep,      f[i].dep,      sizeof(r.dep));
    strlcpy(r.arr,      f[i].arr,      sizeof(r.arr));
    strlcpy(r.reg,      f[i].reg,      sizeof(r.reg));
    strlcpy(r.type,     f[i].type,     sizeof(r.type));
    r.seen = millis() | 1;
  }
}

static void applyRoutes(Flight* f, int n) {
  for (int i = 0; i < n; i++) {
    if (!f[i].callsign[0]) continue;
    for (int j = 0; j < ROUTE_CACHE_SIZE; j++) {
      const RouteEntry& r = s_routes[j];
      if (strcmp(r.callsign, f[i].callsign) != 0) continue;
      if (!f[i].route[0]) {
        strlcpy(f[i].route, r.route, sizeof(f[i].route));
        strlcpy(f[i].dep,   r.dep,   sizeof(f[i].dep));
        strlcpy(f[i].arr,   r.arr,   sizeof(f[i].arr));
      }
      if (!f[i].reg[0])  strlcpy(f[i].reg,  r.reg,  sizeof(f[i].reg));
      if (!f[i].type[0]) strlcpy(f[i].type, r.type, sizeof(f[i].type));
      break;
    }
  }
}

// ─── Parse track JSON doc into flight state ───────────────
static void parseTrackResponse(StaticJsonDocument<512>& doc) {
  if (doc["callsign"].isNull()) {
    if (trackingMode) {
      trackingMode = false;
      trackCallsign[0] = 0;
      trackProgress = -1.0f;
      trackTerritory[0] = 0;
      requestFlights();
    }
    return;
  }
  strlcpy(trackCallsign, doc["callsign"] | "", sizeof(trackCallsign));
  trackingMode = true;
  if (doc.containsKey("error")) {
    strlcpy(trackTerritory, doc["territory"] | "", sizeof(trackTerritory));
    Serial.printf("[TRACK] %s not found\n", trackCallsign);
    return;
  }
  Flight& f = flights[0];
  memset(&f, 0, sizeof(Flight));
  strlcpy(f.callsign, doc["callsign"] | "", sizeof(f.callsign));
  strlcpy(f.reg,      doc["reg"]      | "", sizeof(f.reg));
  strlcpy(f.type,     doc["type"]     | "", sizeof(f.type));
  strlcpy(f.squawk,   doc["squawk"]   | "----", sizeof(f.squawk));
  strlcpy(f.dep,      doc["dep"]      | "", sizeof(f.dep));
  strlcpy(f.arr,      doc["arr"]      | "", sizeof(f.arr));
  strlcpy(f.route,    doc["route"]    | "", sizeof(f.route));
  f.lat   = doc["lat"]       | 0.0f;
  f.lon   = doc["lon"]       | 0.0f;
  f.alt   = doc["alt_baro"]  | 0;
  f.speed = doc["gs"]        | 0;
  f.vs    = doc["baro_rate"] | 0;
  f.track = doc["track"]     | -1;
  f.dist  = haversineKm(HOME_LAT, HOME_LON, f.lat, f.lon);
  f.status = deriveStatus(f.alt, f.vs, f.dist);
  toUpperStr(f.callsign); toUpperStr(f.reg); toUpperStr(f.type);
  flightCount = 1; flightIndex = 0;
  trackProgress = doc["progress"].isNull() ? -1.0f : (float)doc["progress"];
  strlcpy(trackTerritory, doc["territory"] | "", sizeof(trackTerritory));
  renderTrackFlight(flights[0]);
}

// ─── Fetch tracking mode status from proxy (network task) ─
static bool getTrackBody(char* body, int maxLen) {
  body[0] = 0;
  if (!wifiOk()) return false;
  unsigned long t0 = millis();
  WiFiClientSecure tcp;
  tcp.setInsecure();
  tcp.setTimeout(8000);
  esp_task_wdt_reset();
  char url[80];
  snprintf(url, sizeof(url), "https://%s/track", PROXY_HOST);
  HTTPClient http;
  http.begin(tcp, url);
  http.setTimeout(8000);
  int code = http.GET();
  esp_task_wdt_reset();
  if (code != 200) {
    Serial.printf("[TRACK] HTTP %d\n", code);
    http.end();
    return false;
  }
  int bpos = 0;
  WiFiClient* stream = http.getStreamPtr();
  unsigned long dl = millis() + 8000;
  while (millis() < dl && (http.connected() || stream->available())
         && bpos < maxLen - 1) {
    int avail = stream->available();
    if (avail > 0) {
      bpos += stream->readBytes((uint8_t*)(body + bpos), min(avail, maxLen - bpos - 1));
    } else { delay(5); }
    esp_task_wdt_reset();
  }
  body[bpos] = 0;
  http.end();
  esp_task_wdt_reset();
  Serial.printf("[TRACK] Fetched (%lu ms)\n", millis() - t0);
  return true;
}

// ─── Apply a /track body (main loop: may render) ──────────
static void applyTrackBody(const char* body) {
  StaticJsonDocument<512> doc;
  if (deserializeJson(doc, body) != DeserializationError::Ok) {
    Serial.println("[TRACK] JSON parse error");
    return;
  }
  parseTrackResponse(doc);
}

// ─── Send heartbeat to proxy ─────────────────────────────
void sendHeartbeat() {
  if (!wifiOk()) return;
  WiFiClientSecure tcp;
  tcp.setInsecure();
  tcp.setTimeout(8000);
  esp_task_wdt_reset();
  if (!tcp.connect(PROXY_HOST, PROXY_PORT, 5000)) {
    Serial.println("[HB] Connect failed");
    return;
  }
  esp_task_wdt_reset();
  char body[256];
  snprintf(body, sizeof(body),
    "{\"device\":\"echo\",\"fw\":\"%s\",\"heap\":%d,\"uptime\":%lu,"
    "\"rssi\":%d,\"flights\":%d,\"source\":%d,\"location\":\"%s\"}",
    FW_VERSION, ESP.getFreeHeap(), millis() / 1000,
    WiFi.RSSI(), flightCount, dataSource, LOCATION_NAME);
  char url[120];
  snprintf(url, sizeof(url), "https://%s/device/heartbeat", PROXY_HOST);
  HTTPClient http;
  http.begin(tcp, url);
  http.setTimeout(5000);
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(body);
  http.end();
  esp_task_wdt_reset();
  if (code != 200) { Serial.printf("[HB] Unexpected response: %d\n", code); }
  Serial.printf("[HB] Heartbeat sent (%d)\n", code);
}

// ─── Extract flights from a parsed JSON doc ────────────
int extractFlights(DynamicJsonDocument& doc) {
  JsonArray ac = doc["ac"].as<JsonArray>();
  int newCount = 0;
  for (JsonObject a : ac) {
    if (newCount >= 20) break;
    float lat = a["lat"] | 0.0f;
    float lon = a["lon"] | 0.0f;
    int   alt = a["alt_baro"] | 0;
    if (alt < ALT_FLOOR_FT || lat == 0.0f) continue;
    float dist = haversineKm(HOME_LAT, HOME_LON, lat, lon);
    if (dist > GEOFENCE_KM) continue;
    Flight& f = newFlights[newCount];
    memset(&f, 0, sizeof(Flight));
    const char* cs = a["flight"] | "";
    strlcpy(f.callsign, cs, sizeof(f.callsign));
    for (int i = strlen(f.callsign)-1; i >= 0 && f.callsign[i] == ' '; i--) f.callsign[i] = 0;
    strlcpy(f.reg,    a["r"]      | "",     sizeof(f.reg));
    strlcpy(f.type,   a["t"]      | "",     sizeof(f.type));
    strlcpy(f.squawk, a["squawk"] | "----", sizeof(f.squawk));
    strlcpy(f.route,  a["route"]  | "",     sizeof(f.route));
    strlcpy(f.dep,    a["dep"]    | "",     sizeof(f.dep));
    strlcpy(f.arr,    a["arr"]    | "",     sizeof(f.arr));
    f.lat   = lat; f.lon = lon; f.alt = alt;
    f.speed = (int)(a["gs"]       | 0.0f);
    f.vs    = a["baro_rate"]      | 0;
    f.track = (int)(a["track"]    | -1.0f);
    f.dist  = dist;
    f.status = deriveStatus(alt, f.vs, dist);
    toUpperStr(f.callsign); toUpperStr(f.reg); toUpperStr(f.type);
    newCount++;
  }
  sortFlightsByDist(newFlights, newCount);
  return newCount;
}

// ─── Flights, network part (network task) ──────────────
// Order: home receiver on the LAN, then proxy, then direct API. While the
// receiver is up the proxy is still fetched every ROUTE_REFRESH_MS, for
// routes and the SD cache. Touches only s_proxyBuf, newFlights, g_jsonDoc
// and the route cache, which the main loop leaves alone during a fetch.
static int  s_proxyLen   = 0;
static bool s_proxyFresh = false;

static int fetchProxyFlights() {
  s_proxyLen = 0;
  int maxBlock = ESP.getMaxAllocHeap();
  if (maxBlock < 8000) {
    logTs("FETCH", "WARN: heap fragmented (maxblk %d), skipping proxy", maxBlock);
    return -1;
  }
  int len = fetchFromProxy(s_proxyBuf, PROXY_BUF_SIZE);
  if (len <= 0) return -1;
  esp_task_wdt_reset();
  int n = parsePayload(s_proxyBuf, len);
  if (n < 0) return -1;
  s_proxyLen = len;
  s_proxyFresh = true;
  s_lastProxyMs = millis();
  rememberRoutes(newFlights, n);
  return n;
}

static int fetchFlightsNet(int& src) {
  logTs("FETCH", "Start (heap %d, maxblk %d)", ESP.getFreeHeap(), ESP.getMaxAllocHeap());
  memset(newFlights, 0, sizeof(newFlights));
  src = 0;
  s_proxyFresh = false;
  if (!wifiOk()) {
    logTs("FETCH", "WiFi not connected, skipping network");
    return -1;
  }
  bool localUp = localFeedReady();
  bool proxyDue = s_lastProxyMs == 0 || millis() - s_lastProxyMs >= ROUTE_REFRESH_MS;
  bool proxyTried = !localUp || proxyDue;
  int newCount = proxyTried ? fetchProxyFlights() : -1;
  if (localUp) {
    memset(newFlights, 0, sizeof(newFlights));
    int n = fetchFromLocal();
    if (n >= 0) {
      applyRoutes(newFlights, n);
      src = 3;
      return n;
    }
    memset(newFlights, 0, sizeof(newFlights));
    if (!proxyTried)          newCount = fetchProxyFlights();
    else if (s_proxyLen > 0)  newCount = parsePayload(s_proxyBuf, s_proxyLen);
  }
  if (newCount < 0) {
    logTs("FETCH", "Proxy empty/skipped, trying direct API...");
    esp_task_wdt_reset();
    memset(newFlights, 0, sizeof(newFlights));
    newCount = fetchAndParseDirectAPI();
    if (newCount >= 0) src = 1;
  }
  return newCount;
}

// ─── Flights, main-loop part: SD cache fallback + render ─
static void applyFlights(int newCount, int src) {
  bool fromCache = false;
  if (s_proxyFresh) writeCache(s_proxyBuf);

  if (newCount < 0) {
    logTs("FETCH", "Network failed, trying SD cache...");
    String cached = readCache();
    if (!cached.isEmpty()) {
      newCount = parsePayload(cached.c_str(), cached.length());
      fromCache = true;
      src = 2;
      Serial.println("Using cached data.");
    } else {
      renderMessage("NO DATA", "ALL SOURCES FAILED");
      isFetching = false;
      return;
    }
  }

  if (newCount < 0) {
    renderMessage("JSON ERROR", fromCache ? "CACHE CORRUPT" : "BAD RESPONSE");
    isFetching = false;
    return;
  }

  dataSource = src;
  memcpy(flights, newFlights, sizeof(Flight) * newCount);
  flightCount = newCount;
  flightIndex = 0;
  isFetching  = false;
  usingCache  = fromCache;

  for (int i = 0; i < flightCount; i++) logFlight(flights[i]);
  esp_task_wdt_reset();
  if (flightCount == 0) {
    logTs("FETCH", "No flights, switching to weather");
    currentScreen = SCREEN_WEATHER;
    renderWeather();
  } else {
    currentScreen = SCREEN_FLIGHT;
    renderFlight(flights[0]);
  }
  logTs("HEAP", "Free:%d MaxBlock:%d", ESP.getFreeHeap(), ESP.getMaxAllocHeap());
}

// ─── Blocking fetch (setup + serial "fetch" command) ───
void fetchFlights() {
  isFetching = true;
  int src;
  int n = fetchFlightsNet(src);
  applyFlights(n, src);
}

// ─── Parse weather JSON body into wx ────────────────────
static bool parseWeatherBody(const char* body, WeatherData& wx) {
  StaticJsonDocument<640> doc;
  if (deserializeJson(doc, body) != DeserializationError::Ok) return false;
  wx.temp            = doc["temp"]            | 0.0f;
  wx.feels_like      = doc["feels_like"]      | 0.0f;
  wx.humidity        = doc["humidity"]        | 0;
  wx.wind_speed      = doc["wind_speed"]      | 0.0f;
  wx.wind_dir        = doc["wind_dir"]        | 0;
  wx.uv_index        = doc["uv_index"]        | 0.0f;
  wx.utc_offset_secs = doc["utc_offset_secs"] | 0;
  strlcpy(wx.condition,     doc["condition"]     | "---", sizeof(wx.condition));
  strlcpy(wx.wind_cardinal, doc["wind_cardinal"] | "?",   sizeof(wx.wind_cardinal));
  strlcpy(wx.tide_dir,      doc["tide_dir"]      | "",    sizeof(wx.tide_dir));
  strlcpy(wx.tide_time,     doc["tide_time"]     | "",    sizeof(wx.tide_time));
  wx.tide_height  = doc["tide_height"] | 0.0f;
  wx.tide_is_high = (strcmp(doc["tide_type"] | "LOW", "HIGH") == 0);
  Serial.printf("[WX] %.1f C  %s  UV %.1f  TIDE %s %s\n",
    wx.temp, wx.condition, wx.uv_index, wx.tide_dir, wx.tide_time);
  return true;
}

// ─── Fetch weather from proxy (Open-Meteo) into wx ───────
static bool getWeather(WeatherData& wx) {
  esp_task_wdt_reset();
  if (!wifiOk()) { Serial.println("[WX] WiFi not connected"); return false; }
  char url[160];
  snprintf(url, sizeof(url), "https://%s/weather?lat=%.4f&lon=%.4f",
           PROXY_HOST, HOME_LAT, HOME_LON);

  for (int attempt = 1; attempt <= 2; attempt++) {
    if (attempt > 1) { Serial.println("[WX] Retrying..."); delay(2000); esp_task_wdt_reset(); }
    WiFiClientSecure tcp;
    tcp.setInsecure();
    tcp.setTimeout(8000);
    esp_task_wdt_reset();
    if (!tcp.connect(PROXY_HOST, PROXY_PORT, 5000)) {
      Serial.printf("[WX] Connect failed (attempt %d/2)\n", attempt);
      continue;
    }
    esp_task_wdt_reset();
    HTTPClient http;
    http.begin(tcp, url);
    http.setTimeout(5000);
    int code = http.GET();
    esp_task_wdt_reset();
    if (code != 200) {
      Serial.printf("[WX] Fetch failed (%d) (attempt %d/2)\n", code, attempt);
      http.end();
      continue;
    }
    String body = http.getString();
    http.end();
    esp_task_wdt_reset();
    if (parseWeatherBody(body.c_str(), wx)) return true;
    Serial.printf("[WX] JSON parse error (attempt %d/2)\n", attempt);
  }
  Serial.println("[WX] All attempts failed");
  return false;
}

// ─── Blocking weather fetch (setup + serial "weather" command) ─
bool fetchWeather() {
  WeatherData wx = {};
  if (!getWeather(wx)) return false;
  wxData = wx;
  wxReady = true;
  return true;
}

// ─── Background network task ────────────────────────────
// TLS fetches take 7-8 s on this board. Running them on core 0 keeps the
// main loop free to poll the touch panel; results are handed back through
// s_netDone and applied (parsed into globals, rendered) by serviceNet().
static TaskHandle_t      s_netTask    = nullptr;
static volatile uint32_t s_netDone    = 0;
static uint32_t          s_netPending = 0;
static bool              s_refetch    = false;
static int               s_flightResult = -1;
static int               s_flightSrc    = 0;
static char              s_trackBody[512];
static bool              s_trackOk      = false;
static WeatherData       s_wxNew;
static bool              s_wxOk         = false;

static void netWorker(void*) {
  esp_task_wdt_add(NULL);
  for (;;) {
    uint32_t jobs = 0;
    xTaskNotifyWait(0, UINT32_MAX, &jobs, pdMS_TO_TICKS(1000));
    esp_task_wdt_reset();
    if (!jobs || otaActive) continue;
    if (jobs & NET_HEARTBEAT) sendHeartbeat();
    if (jobs & NET_TRACK)     s_trackOk = getTrackBody(s_trackBody, sizeof(s_trackBody));
    if (jobs & NET_FLIGHTS)   s_flightResult = fetchFlightsNet(s_flightSrc);
    if (jobs & NET_WEATHER) {
      s_wxNew = {};
      s_wxOk = getWeather(s_wxNew);
    }
    __atomic_or_fetch(&s_netDone, jobs, __ATOMIC_RELEASE);
  }
}

void startNetTask() {
  if (s_netTask) return;
  if (xTaskCreatePinnedToCore(netWorker, "net", 10240, nullptr, 1, &s_netTask, 0) != pdPASS) {
    Serial.println("[NET] FATAL: could not start network task");
    ESP.restart();
  }
}

bool netPending(uint32_t jobs) { return (s_netPending & jobs) != 0; }

void requestNet(uint32_t jobs) {
  jobs &= ~s_netPending;
  if (!jobs || !s_netTask) return;
  s_netPending |= jobs;
  xTaskNotify(s_netTask, jobs, eSetBits);
}

void requestFlights() {
  if (isFetching) { s_refetch = true; return; }
  isFetching = true;
  requestNet(NET_TRACK | NET_FLIGHTS);
  if (currentScreen == SCREEN_FLIGHT && flightCount > 0) drawStatusBar();
}

void serviceNet() {
  uint32_t done = __atomic_exchange_n(&s_netDone, 0, __ATOMIC_ACQUIRE);
  if (!done) return;
  s_netPending &= ~done;
  if (done & NET_TRACK) {
    if (s_trackOk) applyTrackBody(s_trackBody);
    trackCountdown = TRACK_REFRESH_SECS;
  }
  if (done & NET_FLIGHTS) {
    if (trackingMode) isFetching = false;
    else applyFlights(s_flightResult, s_flightSrc);
    countdown = REFRESH_SECS;
    lastCycle = millis();
    if (s_refetch && !trackingMode) { s_refetch = false; requestFlights(); }
  }
  if (done & NET_WEATHER) {
    if (s_wxOk) { wxData = s_wxNew; wxReady = true; }
    wxCountdown = s_wxOk ? WX_REFRESH_SECS : 60;
    if (currentScreen == SCREEN_WEATHER) renderWeather();
  }
}

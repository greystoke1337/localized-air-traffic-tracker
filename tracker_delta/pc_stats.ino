// ─── Serial input: PC stats from the companion app + debug commands ─────────
// The loop task blocks for seconds during HTTPS fetches, so a separate task
// drains the USB serial port. JSON lines from the PC go straight to the SYS
// page; anything else is handed to checkSerialCmd() in the loop.

#define SERIAL_LINE_MAX 1024
#define CMD_LINE_MAX    96

static char          s_cmd_line[CMD_LINE_MAX];
static volatile bool s_cmd_ready = false;
static volatile uint32_t s_sys_count = 0;
static volatile uint32_t s_sys_last_ms = 0;

static float jnum(JsonObjectConst o, const char *key)
{
  JsonVariantConst v = o[key];
  return v.is<float>() ? v.as<float>() : -1.0f;
}

static void handleSysLine(const char *line)
{
  JsonDocument doc;
  if (deserializeJson(doc, line)) return;
  JsonObjectConst o = doc.as<JsonObjectConst>();
  if (strcmp(o["t"] | "", "sys") != 0) return;

  lvgl_sys_t s;
  s.cpu           = jnum(o, "cpu");
  s.cpu_temp      = jnum(o, "cpuT");
  s.cpu_ghz       = jnum(o, "ghz");
  s.gpu           = jnum(o, "gpu");
  s.gpu_temp      = jnum(o, "gpuT");
  s.gpu_watts     = jnum(o, "gpuW");
  s.vram_used_gb  = jnum(o, "vramU");
  s.vram_total_gb = jnum(o, "vramT");
  s.ram           = jnum(o, "ram");
  s.ram_used_gb   = jnum(o, "ramU");
  s.ram_total_gb  = jnum(o, "ramT");
  s.disk          = jnum(o, "disk");
  s.net_down_mbps = jnum(o, "dn");
  s.net_up_mbps   = jnum(o, "up");
  s.uptime_h      = jnum(o, "upH");
  s.cores = 0;
  for (JsonVariantConst c : o["cores"].as<JsonArrayConst>()) {
    if (s.cores >= SYS_CORES) break;
    s.core[s.cores++] = c.as<float>();
  }
  s.fans = 0;
  for (JsonArrayConst f : o["fans"].as<JsonArrayConst>()) {
    if (s.fans >= SYS_FANS) break;
    strlcpy(s.fan_name[s.fans], f[0] | "FAN", sizeof(s.fan_name[0]));
    s.fan_rpm[s.fans]  = f[1] | 0;
    s.fan_duty[s.fans] = f[2].is<float>() ? f[2].as<float>() : -1.0f;
    s.fans++;
  }
  lvgl_set_sys(&s);
  s_sys_count++;
  s_sys_last_ms = millis();
}

static void serialInTask(void *arg)
{
  static char line[SERIAL_LINE_MAX];
  size_t len = 0;
  bool overflow = false;
  for (;;) {
    while (Serial.available()) {
      int c = Serial.read();
      if (c < 0) break;
      if (c == '\r') continue;
      if (c != '\n') {
        if (len < SERIAL_LINE_MAX - 1) line[len++] = (char)c;
        else overflow = true;
        continue;
      }
      line[len] = '\0';
      if (!overflow && len > 0) {
        if (line[0] == '{') {
          handleSysLine(line);
        } else if (!s_cmd_ready && len < CMD_LINE_MAX) {
          memcpy(s_cmd_line, line, len + 1);
          s_cmd_ready = true;
        }
      }
      len = 0;
      overflow = false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void serialInInit()
{
  xTaskCreatePinnedToCore(serialInTask, "serial_in", 8192, NULL, 2, NULL, 0);
}

// Returns true and fills out when a command line is waiting
bool takeSerialCmd(String &out)
{
  if (!s_cmd_ready) return false;
  out = s_cmd_line;
  s_cmd_ready = false;
  return true;
}

uint32_t pcStatsCount()  { return s_sys_count; }
uint32_t pcStatsAgeMs()  { return s_sys_count ? millis() - s_sys_last_ms : 0; }

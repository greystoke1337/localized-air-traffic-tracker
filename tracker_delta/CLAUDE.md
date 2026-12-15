# Delta — Waveshare ESP32-S3-Touch-LCD-3.49 (640×172 landscape, LVGL v9)

Desk assistant with ECAM-style pages that rotate every 15 s: SRV (proxy `/stats`: status, req/min, cache, errors, response time, memory, CPU; alternate view is a requests-per-minute bar chart for the last hour), TFC (nearest aircraft from `/flights`), WX (`/weather`), SYS (PC stats sent over USB serial by `tools/delta-sys`: CPU/GPU load and temperature, RAM, VRAM, network; alternate view is per-thread CPU load, fan speeds and duty, plus clock, GPU power, disk and uptime; shows NO DATA and drops out of rotation when nothing arrives for 5 s), CAB (room sound level in dB SPL from the ES7210 mics, with peak and 1-minute average; alternate view is 10 minutes of 10 s averages) and VIS (32-band spectrum visualizer; alternate view is a scrolling level envelope). CAB and VIS are off by default (`SOUND_PAGES 0` in config.h: no views, tabs or audio task). Swipe to change page (swipes slide the page in over 250 ms, `SLIDE_MS`; rotation, tabs and auto calls switch instantly), tap the page body for its alternate view, hold 0.8 s to pin the page, tap a footer tab to jump. Rotation resumes 60 s after the last touch unless pinned. A new aircraft overhead (< 2 km, < 8,000 ft) or an emergency squawk calls up TFC for 20 s (`AUTO_CALL_HOLD_MS`), unless a page is pinned.

## Build & Flash

```bash
./build.sh delta [COMx]    # compile + upload (COM8 default; has also enumerated as COM4)
./build.sh delta-compile   # compile only
```

- FQBN: `esp32:esp32:esp32s3:PSRAM=opi,USBMode=hwcdc,CDCOnBoot=cdc,...` (see `build.sh` for exact string)
- COM8 (running)
- Serial monitor: 115200 baud

## Serial Debug Workflow

**IMPORTANT:** `arduino-cli monitor` does NOT set DTR on Windows — HWCDC drops all output.
Use PowerShell (`tools/serial_monitor.ps1`) or the Arduino IDE Serial Monitor instead.

```powershell
# Monitor (interactive, Ctrl-C to stop):
.\tools\serial_monitor.ps1 -Port COM4 -Seconds 300

# Capture log:
.\tools\serial_monitor.ps1 -Port COM4 -Seconds 120 | Tee-Object logs/delta-debug.log
```

Serial commands (type in monitor):

```
heap      query heap stats (free, max block, fragmentation)
wifi      SSID, RSSI, IP, MAC
config    dump all config constants
diag      heap + wifi + uptime combined
fetch     trigger fetchNearest() immediately
page <n>  show page n (0=SRV 1=TFC 2=WX 3=SYS 4=CAB 5=VIS)
pin       toggle page pin
touch     last touch point and its age (check touch mapping)
snd       current sound level and SPL offset
cal <db>  calibrate: set the offset so the current reading equals a phone sound meter's dB (saved in NVS)
sys       PC stats lines received and age of the last one
state     uptime + heap + wifi status
restart   reboot device
help      list all commands
```

Serial output format: `[uptime_s.ms][TAG] message`

Tags: `BOOT`, `WIFI`, `WX`, `NEAR`, `SRV`, `SND`, `SYS`

### Why arduino-cli monitor fails

Delta uses `USBMode=hwcdc` (ESP32-S3 internal USB JTAG/Serial controller) with `CDCOnBoot=cdc`.
HWCDC only transmits when a USB host has the port open with DTR asserted.
`arduino-cli monitor` on Windows opens the port but does not assert DTR → device sees no host → all
`Serial.print()` calls are silently dropped. PowerShell's `[System.IO.Ports.SerialPort]` sets DTR
by default and works correctly.

## PC companion (SYS page)

`tools/delta-sys/delta_sys.py` ("Delta PC Stats") runs on the PC under `pythonw.exe`, started from the Windows Startup folder by `install.ps1`, with a tray icon (green triangle = sending, amber = looking for Delta, grey = paused) whose menu pauses it (same pause file as build.sh), opens the logs folder or quits. Once a second it writes one JSON line to Delta's COM port: `{"t":"sys","cpu":..,"cpuT":..,"ghz":..,"gpu":..,"gpuT":..,"gpuW":..,"vramU":..,"vramT":..,"ram":..,"ramU":..,"ramT":..,"disk":..,"dn":..,"up":..,"upH":..,"cores":[..],"fans":[["CPU",rpm,duty%],..]}`. Missing keys show `--`. Fans (up to 4) come from LibreHardwareMonitor: board headers that have ever spun, plus one GPU entry. GPU stats come from NVML (`nvidia-ml-py`, falling back to `nvidia-smi`); CPU temperature and real clocks need LibreHardwareMonitor running with its Remote Web Server on port 8085, otherwise CPU TEMP shows `--`.

- It finds Delta by probing Espressif USB ports (VID 303A) with `help`, or use `--port COM4`. `--once` prints one message and exits.
- It holds the COM port, so `build.sh delta ...` creates `~/.delta-sys-pause` while it runs and the app lets go of the port. Create that file by hand before using `serial_monitor.ps1`. Delta's own log output is saved to `%LOCALAPPDATA%\delta-sys\delta-serial.log` while the app runs.
- On Delta, `pc_stats.ino` runs a serial reader task on core 0 (the loop blocks for seconds during HTTPS fetches). Lines starting with `{` go to `lvgl_set_sys()`; other lines are queued for `checkSerialCmd()` in the loop.

## Rendering Stack

Delta uses **LVGL v9** via `lvgl_port.c` — not TFT_eSPI or LovyanGFX.

- All widget creation and LVGL object handles live in `lvgl_port.c`
- UI updates go through `lvgl_set_cell()`, `lvgl_set_list_row()` and `lvgl_set_memo()` in `lvgl_port.h`, using the `ECAM_*` colours defined there
- Pages, views and cell labels are tables at the top of the dashboard section of `lvgl_port.c` (`PAGE_CODE`, `CELL_LABELS`). Each view is a 4×2 grid of cyan label over green value, except TFC: its main view is an Echo-style flight card (`build_flight()`, filled by `lvgl_set_flight()`) and its alternate view a 4-row closest-aircraft list
- Do NOT call LVGL APIs directly from `.ino` files — always go through the port layer

## Audio

- One I2S port in TDM mode shared by the ES8311 (speaker, unused) and ES7210 (mics), set up by Waveshare's `codec_board` with board type `S3_LCD_3_49`: MCLK 7, BCLK 15, WS 46, mic data 6, speaker data 45, codecs on I2C0 (47/48) at 0x40 (ES7210) and 0x18 (ES8311). EXIO7 on the TCA9554 (0x20) powers the audio path.
- Mic gain is 24 dB, so 0 dBFS ≈ 96 dB SPL before calibration. `cal <db>` adjusts the offset against a phone meter.
- The audio task only pushes to LVGL for the page on screen, and uses a 5 ms lock timeout so it never stalls rendering.

## Network / JSON Pattern

Each fetch endpoint owns a **static `JsonDocument`** allocated once and reused:

```cpp
static JsonDocument s_weather_doc;  // reused every fetchWeather() call
```

- All **HTTPS** fetches (`fetchWeather`, `fetchNearest`, `fetchServer`) use `http.getString()` then parse from the `String` — **not** `http.getStream()`. `WiFiClientSecure::available()` returns 0 at SSL record boundaries (every 4 KB), which ArduinoJson misreads as EOF, producing `IncompleteInput` errors.
- The ArduinoJson filter for `fetchNearest()` is built once via a `static bool s_filter_ready` flag and reused on every call.
- Do **not** switch HTTPS fetches back to `getStream()` — the SSL record boundary bug will return.

## Captive Portal

The portal loop is **bounded** — exits after `PORTAL_TIMEOUT_MS` (5 min) then calls `ESP.restart()`. It no longer loops indefinitely. `WebServer` and `DNSServer` are `static` locals inside `startCaptivePortal()`.

## assert() Usage

`assert()` is used for preconditions (NASA Power of Ten style):
- `assert(strlen(PROXY_HOST) > 0)` before any HTTPS fetch
- `assert(ssid != NULL && strlen(ssid) > 0)` in `saveWiFiConfig()`
- `assert(out != NULL && out_dist != NULL)` in `findClosest()`

Do not remove asserts — they document invariants and catch misuse early.

## Callsign Filtering

Specific callsigns can be excluded from `findClosest()` in `network.ino`. Currently filtered:

- `SSM1`, `SSM2` — calibration transponders, not real traffic

To add more, extend the `strncmp` chain in the `findClosest` loop.

## Dashboard Placeholder Behaviour

All column values initialise to `"--"` until the first successful fetch. On fetch failure the display keeps the last known good value. There is no fake hardcoded data — if a column shows real-looking values, they are live.

## File Layout

| File | Purpose |
|------|---------|
| `tracker_delta.ino` | `setup()` / `loop()`, refresh timers as static locals |
| `config.h` | Location, proxy host, all timing constants, `MAX_AC_COUNT`, `SOUND_PAGES` |
| `lookup_tables.h` | Airline and aircraft type names, copied from Echo (keep in step) |
| `user_config.h` | GPIO pin assignments, LVGL/display hardware config |
| `lvgl_port.c` / `lvgl_port.h` | LVGL initialisation, page framework, touch handling, rotation timer, `lvgl_set_*()` API |
| `network.ino` | `fetchWeather()`, `fetchNearest()`, `fetchServer()`; static JsonDocs; callsign filter; header memo (faults, emergency squawks) |
| `wifi_setup.ino` | `loadWiFiConfig()`, `saveWiFiConfig()`, `connectWiFi()`, `startCaptivePortal()` |
| `audio.ino` | TCA9554 EXIO7 enable, ES7210 mic codec via vendored `src/codec_board` + `src/esp_codec_dev` (from Waveshare's 08_Audio_Test, board V1), audio task on core 1: RMS → dB SPL, 512-point FFT → 32 log bands. Audio is never stored or sent |
| `serial_cmd.ino` | `logTs()`, JSON debug commands, `checkSerialCmd()` |
| `pc_stats.ino` | Serial reader task: PC stats JSON → SYS page, other lines → command queue |

## Key Constants (config.h)

| Constant | Default | Effect |
|----------|---------|--------|
| `HOME_LAT_DEFAULT` | -33.8614 | Home latitude for geofence centre |
| `HOME_LON_DEFAULT` | 151.1397 | Home longitude for geofence centre |
| `TZ_INFO` | Sydney POSIX TZ | Header clock (NTP) |
| `WEATHER_REFRESH_MS` | 300000 | Weather re-fetch interval (5 min) |
| `SERVER_REFRESH_MS` | 10000 | Proxy server stats interval |
| `SRV_SLOW_MS` / `SRV_ERR_1H_MAX` | 1500 / 30 | Above either, SRV shows DEGRADED and the memo cautions |
| `NEAREST_REFRESH_MS` | 10000 | Nearest aircraft interval |
| `PORTAL_TIMEOUT_MS` | 300000 | Captive portal auto-restart timeout |
| `MAX_AC_COUNT` | 100 | Max aircraft scanned in `fetchNearest()` |

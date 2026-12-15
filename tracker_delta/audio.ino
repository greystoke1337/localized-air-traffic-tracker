// ─── Room sound: ES7210 mics → dB SPL meter and spectrum visualizer ─────────
// Codec setup follows Waveshare's 08_Audio_Test for this board (codec_board +
// esp_codec_dev vendored under src/). Audio never leaves the device.
#include "src/codec_board/codec_board.h"
#include "src/codec_board/codec_init.h"
#include "src/tca9554/esp_io_expander_tca9554.h"
#include <Preferences.h>
#include <math.h>

#define AUDIO_RATE       16000
#define AUDIO_FRAMES     512                 /* 32 ms per block, also the FFT size */
#define AUDIO_CH         2
#define MIC_GAIN_DB      24.0f               /* ES7210 PGA; 0 dBFS ≈ 96 dB SPL */
#define SPL_OFFSET_DEF   96.0f               /* dB SPL = dBFS + offset; `cal` adjusts it */
#define SPEC_FLOOR_DB    -80.0f              /* bottom of the visualizer, dBFS per band */
#define SPEC_RANGE_DB    60.0f

static esp_codec_dev_handle_t s_rec = NULL;
static esp_io_expander_handle_t s_io_expander = NULL;
static volatile bool  s_audio_ok   = false;
static volatile float s_db_now     = 0;
static volatile float s_spl_offset = SPL_OFFSET_DEF;

static int16_t s_pcm[AUDIO_FRAMES * AUDIO_CH];
static float   s_re[AUDIO_FRAMES], s_im[AUDIO_FRAMES], s_win[AUDIO_FRAMES];
static float   s_spec[SPEC_BARS], s_spec_peak[SPEC_BARS];
static int     s_band_lo[SPEC_BARS], s_band_hi[SPEC_BARS];
static float   s_wave[WAVE_BARS];
static float   s_trend[SOUND_TREND];

/* In-place radix-2 FFT, n a power of two */
static void fft(float *re, float *im, int n) {
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        float ang = -2.0f * (float)M_PI / len;
        float wr = cosf(ang), wi = sinf(ang);
        for (int i = 0; i < n; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                int a = i + k, b = i + k + len / 2;
                float xr = re[b] * cr - im[b] * ci;
                float xi = re[b] * ci + im[b] * cr;
                re[b] = re[a] - xr; im[b] = im[a] - xi;
                re[a] += xr;        im[a] += xi;
                float t = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = t;
            }
        }
    }
}

/* Log-spaced bands from 60 Hz to 8 kHz over FFT bins */
static void setupBands(void) {
    const float f_lo = 60.0f, f_hi = AUDIO_RATE / 2.0f;
    const float bin_hz = (float)AUDIO_RATE / AUDIO_FRAMES;
    for (int b = 0; b < SPEC_BARS; b++) {
        float f0 = f_lo * powf(f_hi / f_lo, (float)b / SPEC_BARS);
        float f1 = f_lo * powf(f_hi / f_lo, (float)(b + 1) / SPEC_BARS);
        int lo = (int)(f0 / bin_hz), hi = (int)(f1 / bin_hz);
        if (lo < 1) lo = 1;
        if (hi <= lo) hi = lo + 1;
        if (hi > AUDIO_FRAMES / 2) hi = AUDIO_FRAMES / 2;
        s_band_lo[b] = lo;
        s_band_hi[b] = hi;
    }
    for (int i = 0; i < AUDIO_FRAMES; i++)
        s_win[i] = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * i / (AUDIO_FRAMES - 1));
}

static void audioTask(void *arg) {
    (void)arg;
    float peak_db = 0, peak_hold_ms = 0;
    float min_sum = 0;   int min_n = 0;    /* 1-minute average (energy) */
    float avg_1min = 0;
    float ten_sum = 0;   int ten_n = 0;    /* 10 s trend buckets */
    uint32_t last_ui = 0;

    for (;;) {
        if (esp_codec_dev_read(s_rec, s_pcm, sizeof(s_pcm)) != ESP_CODEC_DEV_OK) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        /* Level from channel 0 (MIC1) */
        double sum = 0;
        for (int i = 0; i < AUDIO_FRAMES; i++) {
            float x = s_pcm[i * AUDIO_CH] / 32768.0f;
            sum += (double)x * x;
            s_re[i] = x * s_win[i];
            s_im[i] = 0;
        }
        float rms  = sqrtf((float)(sum / AUDIO_FRAMES));
        float dbfs = rms > 1e-6f ? 20.0f * log10f(rms) : -120.0f;
        float db   = dbfs + s_spl_offset;
        if (db < 0) db = 0;
        s_db_now = s_db_now * 0.7f + db * 0.3f;

        float ms = 1000.0f * AUDIO_FRAMES / AUDIO_RATE;
        if (db > peak_db || peak_hold_ms <= 0) { peak_db = db; peak_hold_ms = 3000; }
        else peak_hold_ms -= ms;

        float energy = powf(10.0f, db / 10.0f);
        min_sum += energy; min_n++;
        if (min_n * ms >= 60000) { avg_1min = 10.0f * log10f(min_sum / min_n); min_sum = 0; min_n = 0; }
        if (avg_1min == 0 && min_n > 0) avg_1min = 10.0f * log10f(min_sum / min_n);
        ten_sum += energy; ten_n++;
        if (ten_n * ms >= 10000) {
            memmove(s_trend, s_trend + 1, sizeof(float) * (SOUND_TREND - 1));
            s_trend[SOUND_TREND - 1] = 10.0f * log10f(ten_sum / ten_n);
            ten_sum = 0; ten_n = 0;
            lvgl_set_sound_trend(s_trend);
        }

        /* Spectrum: band power in dBFS, scaled to 0..1, fast attack / slow decay */
        fft(s_re, s_im, AUDIO_FRAMES);
        for (int b = 0; b < SPEC_BARS; b++) {
            float p = 0;
            for (int k = s_band_lo[b]; k < s_band_hi[b]; k++) p += s_re[k] * s_re[k] + s_im[k] * s_im[k];
            p /= (s_band_hi[b] - s_band_lo[b]);
            float bdb = p > 1e-12f ? 10.0f * log10f(p) : -120.0f;
            float v = (bdb - SPEC_FLOOR_DB) / SPEC_RANGE_DB;
            v = v < 0 ? 0 : (v > 1 ? 1 : v);
            s_spec[b] = v > s_spec[b] ? v : s_spec[b] * 0.85f;
            s_spec_peak[b] = s_spec[b] > s_spec_peak[b] ? s_spec[b] : s_spec_peak[b] - 0.01f;
        }

        memmove(s_wave, s_wave + 1, sizeof(float) * (WAVE_BARS - 1));
        s_wave[WAVE_BARS - 1] = (dbfs + 70.0f) / 70.0f;

        /* ~30 fps UI, only for the page on screen */
        uint32_t now = millis();
        if (now - last_ui >= 33) {
            last_ui = now;
            int page = lvgl_current_page();
            if (page == PAGE_CAB && lvgl_current_view() == VIEW_MAIN) lvgl_set_sound(s_db_now, peak_db, avg_1min);
            else if (page == PAGE_VIS && lvgl_current_view() == VIEW_MAIN) lvgl_set_spectrum(s_spec, s_spec_peak);
            else if (page == PAGE_VIS) lvgl_set_wave(s_wave);
        }
    }
}

static void loadSplOffset(void) {
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, true);
    s_spl_offset = prefs.getFloat("spl_off", SPL_OFFSET_DEF);
    prefs.end();
}

/* Sets the offset so the current reading equals the given dB SPL (from a phone meter) */
void audioCalibrate(float actual_db) {
    float off = s_spl_offset + (actual_db - s_db_now);
    s_spl_offset = off;
    Preferences prefs;
    prefs.begin(NVS_NAMESPACE, false);
    prefs.putFloat("spl_off", off);
    prefs.end();
    logTs("SND", "calibrated offset=%.1f", off);
}

float audioLevelDb(void) { return s_audio_ok ? s_db_now : -1; }
float audioSplOffset(void) { return s_spl_offset; }

void audioInit(void) {
    i2c_master_bus_handle_t bus = NULL;
    if (i2c_master_get_bus_handle(0, &bus) == ESP_OK && bus) {
        esp_io_expander_new_i2c_tca9554(bus, ESP_IO_EXPANDER_I2C_TCA9554_ADDRESS_000, &s_io_expander);
        if (s_io_expander) {
            esp_io_expander_set_dir(s_io_expander, IO_EXPANDER_PIN_NUM_7, IO_EXPANDER_OUTPUT);
            esp_io_expander_set_level(s_io_expander, IO_EXPANDER_PIN_NUM_7, 1);
        }
    }

    set_codec_board_type("S3_LCD_3_49");
    codec_init_cfg_t cfg = {};
    cfg.in_mode    = CODEC_I2S_MODE_TDM;
    cfg.out_mode   = CODEC_I2S_MODE_TDM;
    cfg.in_use_tdm = false;
    cfg.reuse_dev  = false;
    if (init_codec(&cfg) != 0) { logTs("SND", "codec init failed"); return; }
    s_rec = get_record_handle();
    if (!s_rec) { logTs("SND", "no record handle"); return; }

    esp_codec_dev_set_in_gain(s_rec, MIC_GAIN_DB);
    esp_codec_dev_sample_info_t fs = {};
    fs.sample_rate     = AUDIO_RATE;
    fs.channel         = AUDIO_CH;
    fs.bits_per_sample = 16;
    if (esp_codec_dev_open(s_rec, &fs) != ESP_CODEC_DEV_OK) { logTs("SND", "open failed"); return; }

    loadSplOffset();
    setupBands();
    s_audio_ok = true;
    xTaskCreatePinnedToCore(audioTask, "audio", 8192, NULL, 3, NULL, 1);
    logTs("SND", "mics ok %d Hz, gain %.0f dB, offset %.1f", AUDIO_RATE, MIC_GAIN_DB, (float)s_spl_offset);
}

// Album art off the main loop. Firmware only (ESP-IDF, JPEGDEC, LVGL).
//
// A FreeRTOS task on core 0 at priority 1 (below Wi-Fi/lwIP; ESPHome's
// loop task -- LVGL, touch, knob, API -- runs on core 1) downloads the art
// URL with esp_http_client into PSRAM, decodes it with JPEGDEC at a reduced
// scale (640 -> 320), resamples it bilinearly to ART_SIZE x ART_SIZE RGB565
// into one of two PSRAM output buffers and marks it ready. The main loop
// (`art_poll`) only points the lv_image at a ready buffer. Newest URL wins:
// a track change while a job runs aborts it between reads / before decode.
// Shared state lives under `mux` (fixed-size, no allocation inside).
//
// Before an OTA write and before restart, `art_stop_and_wait` parks the
// task between steps (a core-0 task touching PSRAM across the flash write
// crashed the board in an earlier project).
#pragma once

#include <cstdio>
#include <cstring>
#include <new>

#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if __has_include("esp_crt_bundle.h")
#include "esp_crt_bundle.h"
#define MEDIA_KNOB_ART_CRT_BUNDLE 1
#endif

#include <JPEGDEC.h>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "lvgl.h"

#include "media_knob_logic.h"
#include "media_knob_ui.h"

namespace media_knob {

static const char *const ART_TAG = "media_knob.art";

struct ArtLoader {
  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  ArtJobs jobs;        // under mux
  ArtHandoff handoff;  // under mux
  bool running{true};  // under mux; false while an OTA is being written
  volatile bool busy{false};  // task inside a job (download/decode/resample)
  TaskHandle_t task{nullptr};
  uint16_t *out[ArtHandoff::NBUF]{};
  lv_image_dsc_t dsc[ArtHandoff::NBUF]{};
  JPEGDEC *jpeg{nullptr};
  ArtTap taps[ART_SIZE];
  // Decode target for the JPEGDEC draw callback.
  uint16_t *dec{nullptr};
  int dec_w{0}, dec_h{0};
};

inline ArtLoader &art() {
  static ArtLoader a;
  return a;
}

// Job still wanted (newest request, not stopped)?
inline bool art_alive(uint32_t gen) {
  ArtLoader &a = art();
  taskENTER_CRITICAL(&a.mux);
  bool ok = a.running && !a.jobs.stale(gen);
  taskEXIT_CRITICAL(&a.mux);
  return ok;
}

// Downloads `url` into a PSRAM buffer (caller frees). nullptr when it
// failed, was too big or went stale.
inline uint8_t *art_download(const char *url, uint32_t gen, size_t *len) {
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.timeout_ms = 5000;
  cfg.buffer_size = 4096;
  cfg.disable_auto_redirect = false;
#ifdef MEDIA_KNOB_ART_CRT_BUNDLE
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
#endif
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (c == nullptr) {
    ESP_LOGW(ART_TAG, "http client init failed");
    return nullptr;
  }
  uint8_t *buf = nullptr;
  size_t cap = 0, n = 0;
  bool ok = false;
  do {
    esp_err_t err = esp_http_client_open(c, 0);
    if (err != ESP_OK) {
      ESP_LOGW(ART_TAG, "connect failed: %s", esp_err_to_name(err));
      break;
    }
    int64_t clen = esp_http_client_fetch_headers(c);
    int status = esp_http_client_get_status_code(c);
    if (status != 200) {
      ESP_LOGW(ART_TAG, "HTTP %d", status);
      break;
    }
    if (clen > (int64_t) ART_MAX_BYTES) {
      ESP_LOGW(ART_TAG, "too big: %lld bytes", (long long) clen);
      break;
    }
    cap = clen > 0 ? (size_t) clen : 64 * 1024;
    buf = static_cast<uint8_t *>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM));
    if (buf == nullptr) {
      ESP_LOGW(ART_TAG, "no PSRAM for %u bytes", (unsigned) cap);
      break;
    }
    bool aborted = false;
    for (;;) {
      if (!art_alive(gen)) {
        aborted = true;
        break;
      }
      if (n == cap) {
        if (clen > 0 || cap >= ART_MAX_BYTES) break;  // more than announced / limit
        size_t ncap = cap * 2 > ART_MAX_BYTES ? ART_MAX_BYTES : cap * 2;
        auto *nb = static_cast<uint8_t *>(heap_caps_realloc(buf, ncap, MALLOC_CAP_SPIRAM));
        if (nb == nullptr) break;
        buf = nb;
        cap = ncap;
      }
      size_t want = cap - n > 8192 ? 8192 : cap - n;
      int r = esp_http_client_read(c, reinterpret_cast<char *>(buf + n), (int) want);
      if (r < 0) {
        ESP_LOGW(ART_TAG, "read failed at %u bytes", (unsigned) n);
        break;
      }
      if (r == 0) {
        if (esp_http_client_is_complete_data_received(c)) ok = true;
        else ESP_LOGW(ART_TAG, "connection closed at %u bytes", (unsigned) n);
        break;
      }
      n += (size_t) r;
      if (clen > 0 && n == (size_t) clen) {
        ok = true;
        break;
      }
    }
    if (aborted) ESP_LOGD(ART_TAG, "download dropped: newer request");
  } while (false);
  esp_http_client_close(c);
  esp_http_client_cleanup(c);
  if (!ok) {
    heap_caps_free(buf);
    return nullptr;
  }
  *len = n;
  return buf;
}

// JPEGDEC hands over blocks of decoded pixels; copy them into `dec`.
inline int art_draw(JPEGDRAW *d) {
  ArtLoader &a = art();
  if (a.dec == nullptr) return 0;
  int w = d->iWidthUsed > 0 ? d->iWidthUsed : d->iWidth;
  if (d->x + w > a.dec_w) w = a.dec_w - d->x;
  int h = d->iHeight;
  if (d->y + h > a.dec_h) h = a.dec_h - d->y;
  if (w <= 0 || h <= 0 || d->x < 0 || d->y < 0) return 1;
  for (int y = 0; y < h; y++)
    std::memcpy(a.dec + (size_t) (d->y + y) * a.dec_w + d->x, d->pPixels + (size_t) y * d->iWidth,
                (size_t) w * sizeof(uint16_t));
  return 1;
}

// Decodes and resamples into out[buf]. False on error.
inline bool art_decode(uint8_t *data, size_t len, int buf, int *src_w, int *src_h, int *scale) {
  ArtLoader &a = art();
  JPEGDEC &j = *a.jpeg;
  if (!j.openRAM(data, (int) len, art_draw)) {
    ESP_LOGW(ART_TAG, "not a JPEG (error %d)", j.getLastError());
    return false;
  }
  bool ok = false;
  do {
    if (j.getJPEGType() == JPEG_MODE_PROGRESSIVE) {
      ESP_LOGW(ART_TAG, "progressive JPEG not supported");
      break;
    }
    const int w = j.getWidth(), h = j.getHeight();
    *src_w = w;
    *src_h = h;
    const int s = art_jpeg_scale(w, h, ART_SIZE);
    *scale = s;
    const int dw = art_scaled_dim(w, s), dh = art_scaled_dim(h, s);
    if (w <= 0 || h <= 0 || dw > ART_MAX_DECODED_SIDE || dh > ART_MAX_DECODED_SIDE) {
      ESP_LOGW(ART_TAG, "unsupported size %dx%d", w, h);
      break;
    }
    a.dec = static_cast<uint16_t *>(heap_caps_malloc((size_t) dw * dh * 2, MALLOC_CAP_SPIRAM));
    if (a.dec == nullptr) {
      ESP_LOGW(ART_TAG, "no PSRAM for the decode buffer");
      break;
    }
    std::memset(a.dec, 0, (size_t) dw * dh * 2);
    a.dec_w = dw;
    a.dec_h = dh;
    j.setPixelType(RGB565_LITTLE_ENDIAN);  // LVGL's RGB565 (native uint16)
    const int opt = s == 2 ? JPEG_SCALE_HALF : s == 4 ? JPEG_SCALE_QUARTER : s == 8 ? JPEG_SCALE_EIGHTH : 0;
    if (!j.decode(0, 0, opt)) {
      ESP_LOGW(ART_TAG, "decode failed (error %d)", j.getLastError());
      break;
    }
    ok = true;
  } while (false);
  j.close();
  if (ok) {
    vTaskDelay(1);
    // Even zoom hides thin frames baked into some covers (see art_zoom_crop).
    const ArtCrop crop = art_zoom_crop(a.dec_w, a.dec_h);
    art_resample(a.dec, a.dec_w, crop, a.out[buf], ART_SIZE, a.taps);
  }
  heap_caps_free(a.dec);
  a.dec = nullptr;
  return ok;
}

inline void art_task(void *) {
  ArtLoader &a = art();
  static char url[ART_URL_MAX];
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
    uint32_t gen = 0;
    int buf = -1;
    taskENTER_CRITICAL(&a.mux);
    bool go = a.running && a.jobs.take(url, &gen);
    if (go) {
      buf = a.handoff.begin_write();
      a.busy = true;
    }
    taskEXIT_CRITICAL(&a.mux);
    if (!go) continue;

    const int64_t t0 = esp_timer_get_time();
    size_t len = 0;
    uint8_t *data = art_download(url, gen, &len);
    const int64_t t1 = esp_timer_get_time();
    bool ok = false, dropped = data == nullptr && !art_alive(gen);
    int w = 0, h = 0, s = 1;
    if (data != nullptr) {
      vTaskDelay(1);
      if (art_alive(gen)) ok = art_decode(data, len, buf, &w, &h, &s);
      else dropped = true;
      heap_caps_free(data);
    }
    const int64_t t2 = esp_timer_get_time();
    if (ok)
      ESP_LOGI(ART_TAG, "%u bytes, %dx%d /%d -> %d px: download %lld ms, decode+scale %lld ms (core 0)",
               (unsigned) len, w, h, s, ART_SIZE, (long long) ((t1 - t0) / 1000), (long long) ((t2 - t1) / 1000));
    else if (!dropped)
      ESP_LOGW(ART_TAG, "failed after %lld ms", (long long) ((t2 - t0) / 1000));

    taskENTER_CRITICAL(&a.mux);
    if (ok)
      a.handoff.publish(buf, gen);
    else if (!dropped)
      a.handoff.fail(gen);
    a.busy = false;
    taskEXIT_CRITICAL(&a.mux);
  }
}

// Called once from on_boot (priority -100). Allocates the output buffers
// and starts the task.
inline bool art_init() {
  ArtLoader &a = art();
  const size_t bytes = (size_t) ART_SIZE * ART_SIZE * sizeof(uint16_t);
  for (int i = 0; i < ArtHandoff::NBUF; i++) {
    a.out[i] = static_cast<uint16_t *>(heap_caps_aligned_alloc(64, bytes, MALLOC_CAP_SPIRAM));
    if (a.out[i] == nullptr) {
      ESP_LOGE(ART_TAG, "no PSRAM for the art buffers");
      return false;
    }
    std::memset(a.out[i], 0, bytes);
    lv_image_dsc_t &d = a.dsc[i];
    d.header.magic = LV_IMAGE_HEADER_MAGIC;
    d.header.cf = LV_COLOR_FORMAT_RGB565;
    d.header.w = ART_SIZE;
    d.header.h = ART_SIZE;
    d.header.stride = ART_SIZE * sizeof(uint16_t);
    d.data_size = bytes;
    d.data = reinterpret_cast<const uint8_t *>(a.out[i]);
  }
  // JPEGDEC keeps ~18 kB of tables and buffers; internal RAM if there is
  // room, PSRAM otherwise.
  void *mem = heap_caps_malloc(sizeof(JPEGDEC), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  const bool internal = mem != nullptr;
  if (mem == nullptr) mem = heap_caps_malloc(sizeof(JPEGDEC), MALLOC_CAP_SPIRAM);
  if (mem == nullptr) {
    ESP_LOGE(ART_TAG, "no memory for the JPEG decoder");
    return false;
  }
  a.jpeg = new (mem) JPEGDEC();
  // Core 0, priority 1: below Wi-Fi/lwIP, off the loop task's core.
  if (xTaskCreatePinnedToCore(art_task, "art", 8192, nullptr, 1, &a.task, 0) != pdPASS) {
    ESP_LOGE(ART_TAG, "art task not started");
    return false;
  }
  ESP_LOGI(ART_TAG, "art task on core 0; decoder (%u bytes) in %s RAM", (unsigned) sizeof(JPEGDEC),
           internal ? "internal" : "PS");
  return true;
}

// Main loop: the art for `url` is wanted ("" = none). Newest wins.
inline void art_request(const std::string &url) {
  ArtLoader &a = art();
  taskENTER_CRITICAL(&a.mux);
  bool ok = a.jobs.request(url.c_str());
  taskEXIT_CRITICAL(&a.mux);
  if (!ok) ESP_LOGW(ART_TAG, "art URL too long (%u chars)", (unsigned) url.size());
  if (a.task != nullptr) xTaskNotifyGive(a.task);
}

// Main loop, every few tens of ms: show a finished frame (pointer swap
// only), or the placeholder when the current job failed.
inline void art_poll() {
  ArtLoader &a = art();
  int buf = -1;
  taskENTER_CRITICAL(&a.mux);
  ArtHandoff::Result r = a.handoff.take(a.jobs.gen, &buf);
  taskEXIT_CRITICAL(&a.mux);
  if (r == ArtHandoff::SHOW) {
    // Plain RGB565 from a variable is drawn straight from the buffer (and
    // LVGL's image cache is off here: LV_CACHE_DEF_SIZE 0), so a buffer
    // refilled with new art never shows stale pixels.
    show_art(&a.dsc[buf]);
  } else if (r == ArtHandoff::FAILED) {
    hide_art();
  }
}

inline void art_set_running(bool on) {
  ArtLoader &a = art();
  taskENTER_CRITICAL(&a.mux);
  a.running = on;
  taskEXIT_CRITICAL(&a.mux);
  if (on && a.task != nullptr) {
    // Re-run the newest request (it may have been dropped while stopped).
    taskENTER_CRITICAL(&a.mux);
    a.jobs.taken = a.jobs.gen - 1;
    taskEXIT_CRITICAL(&a.mux);
    xTaskNotifyGive(a.task);
  }
}

// Stops the task (a running download is dropped at its next read) and
// waits up to timeout_ms until it is idle. Before OTA and restart.
inline void art_stop_and_wait(uint32_t timeout_ms) {
  art_set_running(false);
  const uint32_t start = esphome::millis();
  while (art().busy && esphome::millis() - start < timeout_ms) vTaskDelay(1);
}

}  // namespace media_knob

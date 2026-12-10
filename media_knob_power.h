#pragma once
// Light idle: while the screen is off, the CPU may drop from 320 MHz to a low
// clock and LVGL is paused (see docs/design.md "Power").
//
// ESP-IDF power management (CONFIG_PM_ENABLE) runs the CPU at min_freq_mhz
// unless someone holds a CPU_FREQ_MAX lock. We hold one while awake and
// release it in light idle; the Wi-Fi driver takes its own locks while it
// works, so Wi-Fi and the HA connection keep running normally.
//
// Measured (CONFIG_PM_PROFILING, esp_pm_dump_locks): in light idle the CPU
// sits at 53 MHz, not 40, because the encoder's PCNT unit holds an
// APB_FREQ_MAX lock; it runs at 320 MHz only while a task is busy (the
// rtos0/rtos1 locks, ~6-9 % of the time).

#include "esphome/core/log.h"
#include "esp_pm.h"

namespace media_knob {

constexpr const char *POWER_TAG = "power";

struct Power {
  esp_pm_lock_handle_t awake{nullptr};
  bool ok{false};    // power management configured
  bool idle{false};  // in light idle (lock released)
};

inline Power &power() {
  static Power p;
  return p;
}

// Call once at boot. Without it (or if it fails) the CPU simply stays at
// full speed and light idle only pauses LVGL.
inline void power_init(int max_mhz, int min_mhz) {
  Power &p = power();
  esp_pm_config_t cfg = {};
  cfg.max_freq_mhz = max_mhz;
  cfg.min_freq_mhz = min_mhz;
  cfg.light_sleep_enable = false;
  esp_err_t e = esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "awake", &p.awake);
  if (e == ESP_OK) e = esp_pm_lock_acquire(p.awake);
  if (e == ESP_OK) e = esp_pm_configure(&cfg);
  if (e != ESP_OK) {
    ESP_LOGW(POWER_TAG, "Power management not available: %s", esp_err_to_name(e));
    return;
  }
  p.ok = true;
  ESP_LOGI(POWER_TAG, "Power management on: %d-%d MHz", min_mhz, max_mhz);
}

// Enter (true) or leave (false) light idle. Returns true if it changed.
inline bool power_set_idle(bool idle) {
  Power &p = power();
  if (idle == p.idle) return false;
  p.idle = idle;
  if (p.ok) {
    if (idle)
      esp_pm_lock_release(p.awake);
    else
      esp_pm_lock_acquire(p.awake);
  }
  ESP_LOGI(POWER_TAG, "%s light idle", idle ? "Enter" : "Leave");
  return true;
}

}  // namespace media_knob

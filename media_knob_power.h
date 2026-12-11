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

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esphome/core/log.h"
#include <cstring>
#include <string>

namespace media_knob {

constexpr const char *POWER_TAG = "power";

struct Power {
  esp_pm_lock_handle_t awake{nullptr};
  bool ok{false};    // power management configured
  bool idle{false};  // in light idle (lock released)
  bool panel_asleep{false};  // ST77916 in sleep mode (0x10)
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

// ---- last Spotify device, kept in RTC memory through deep sleep (lost on
// power-off), for resuming after Spotify dropped the session.
static RTC_DATA_ATTR char rtc_last_source[64];

inline void remember_source(const std::string &name) {
  if (name.empty() || name.size() >= sizeof rtc_last_source || name == rtc_last_source) return;
  memcpy(rtc_last_source, name.c_str(), name.size() + 1);
}
inline std::string last_source() { return std::string(rtc_last_source); }

// ---- touch retry: the CST816 sometimes misses its chip-id read at boot
// (seen once after an OTA restart); one restart fixes it. The counter in
// RTC memory survives the restart, so this never loops.
static RTC_NOINIT_ATTR uint32_t rtc_touch_retry;
constexpr uint32_t TOUCH_RETRY_MAGIC = 0x70C4u;

// True if the caller should restart once to retry the touch controller.
inline bool touch_retry_due(bool touch_failed) {
  if (!touch_failed) {
    rtc_touch_retry = 0;
    return false;
  }
  if (rtc_touch_retry == TOUCH_RETRY_MAGIC) return false;  // already retried
  rtc_touch_retry = TOUCH_RETRY_MAGIC;
  return true;
}

// ---- deep sleep
// Pins: backlight PWM (held low while asleep) and the knob lines, which
// idle high through the board's 10k pull-ups and pulse low per detent.
constexpr gpio_num_t BACKLIGHT_PIN = GPIO_NUM_5;
constexpr uint64_t KNOB_WAKE_MASK = (1ULL << 6) | (1ULL << 7);

// True when this boot is a timer wake-up (a quiet check-in).
inline bool woke_by_timer() { return esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER; }

// Early at boot: let LEDC drive the backlight pin again.
inline void power_boot_release() { gpio_hold_dis(BACKLIGHT_PIN); }

// Right before deep_sleep.enter (which adds the timer): wake on the knob,
// keep the backlight off.
inline void power_prepare_deep_sleep() {
  esp_err_t e = esp_sleep_enable_ext1_wakeup_io(KNOB_WAKE_MASK, ESP_EXT1_WAKEUP_ANY_LOW);
  if (e != ESP_OK) ESP_LOGW(POWER_TAG, "Knob wake-up not set: %s", esp_err_to_name(e));
  gpio_hold_en(BACKLIGHT_PIN);
}

// esp_reset_reason() as a StartKind (media_knob_logic.h).
inline StartKind start_kind() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return StartKind::POWER_ON;
    case ESP_RST_BROWNOUT: return StartKind::BROWNOUT;
    case ESP_RST_PANIC: return StartKind::CRASH;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return StartKind::WATCHDOG;
    case ESP_RST_SW: return StartKind::SOFTWARE;
    case ESP_RST_DEEPSLEEP: return StartKind::DEEP_SLEEP;
    default: return StartKind::OTHER;
  }
}

}  // namespace media_knob

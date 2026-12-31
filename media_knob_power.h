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
#include "driver/rtc_io.h"
#include "esp_private/sleep_retention.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "media_knob_sd.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace media_knob {

constexpr const char *POWER_TAG = "power";

struct Power {
  esp_pm_lock_handle_t awake{nullptr};
  bool ok{false};    // power management configured
  bool idle{false};  // in light idle (lock released)
  bool panel_asleep{false};  // ST77916 in sleep mode (0x10)
  bool standby{false};  // Wi-Fi off, automatic light sleep (Zigbee build)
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

// Knob lines (RTC pins): wake-up from deep sleep and from standby.
constexpr uint64_t KNOB_WAKE_MASK = (1ULL << 6) | (1ULL << 7);
// Touch controller INT (low while it reports a touch). Not an RTC pin: it
// can wake light sleep (GPIO wake-up), never deep sleep.
constexpr gpio_num_t TOUCH_WAKE_PIN = GPIO_NUM_8;

// ---- standby (Zigbee build, docs/zigbee-design.md section 7): Wi-Fi is
// off and the chip light-sleeps whenever every task is idle, waking for the
// Zigbee polls and the ESPHome loop. A knob turn wakes it through ext1 on
// the knob lines (RTC pins, idle high, a low pulse per detent); the PCNT
// misses that detent, so the light-sleep exit callback looks at the wake
// cause. Touch (GPIO8, not an RTC pin) wakes it as a GPIO wake-up.
// Needs CONFIG_FREERTOS_USE_TICKLESS_IDLE and CONFIG_PM_LIGHT_SLEEP_CALLBACKS.
//
// Spike instrumentation: each step leaves a mark in RTC memory, so a crash
// in standby can be told on the next boot (no serial port needed).

static volatile uint32_t g_sleep_count = 0;  // light sleeps in this standby
static volatile int64_t g_slept_us = 0;      // time spent in them
static volatile bool g_knob_woke = false;    // ext1 ended a light sleep
static volatile bool g_touch_woke = false;   // touch INT ended a light sleep
static uint32_t g_standby_since_ms = 0;

constexpr uint32_t STANDBY_MAGIC = 0x53544231;  // "STB1"
static RTC_NOINIT_ATTR uint32_t rtc_standby_magic;
static RTC_NOINIT_ATTR uint32_t rtc_standby_stage;

enum StandbyStage : uint32_t {
  STAGE_NONE = 0,
  STAGE_ENTERING = 1,  // before Wi-Fi off
  STAGE_WIFI_OFF = 2,  // Wi-Fi off, before light sleep on
  STAGE_SLEEPING = 3,  // light sleep allowed
  STAGE_LEAVING = 4,   // light sleep off, before Wi-Fi on
};

inline void standby_mark(uint32_t stage) {
  rtc_standby_magic = STANDBY_MAGIC;
  rtc_standby_stage = stage;
}

// Where the previous boot was in standby when it ended ("" if not in it).
inline std::string standby_mark_at_boot() {
  static const char *const names[] = {"", "entering", "Wi-Fi off", "light sleep", "leaving"};
  if (rtc_standby_magic != STANDBY_MAGIC || rtc_standby_stage == STAGE_NONE || rtc_standby_stage > 4) return "";
  std::string r = std::string("previous boot ended in standby: ") + names[rtc_standby_stage];
  standby_mark(STAGE_NONE);
  return r;
}

inline volatile bool &knob_woke() { return g_knob_woke; }
inline volatile bool &touch_woke() { return g_touch_woke; }

#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
static esp_err_t IRAM_ATTR on_light_sleep_exit(int64_t slept_us, void *) {
  // Also called when the idle time was too short to sleep. The wake cause is
  // then an old one (after a deep-sleep wake-up: still "knob").
  if (slept_us <= 0) return ESP_OK;
  g_sleep_count = g_sleep_count + 1;
  g_slept_us = g_slept_us + slept_us;
  const uint32_t causes = esp_sleep_get_wakeup_causes();
  if (causes & BIT(ESP_SLEEP_WAKEUP_EXT1)) g_knob_woke = true;
  if (causes & BIT(ESP_SLEEP_WAKEUP_GPIO)) g_touch_woke = true;
  return ESP_OK;
}
#endif

// Is the 802.15.4 MAC's sleep retention in place (radio state kept)?
inline bool zigbee_retention_ok() {
  return sleep_retention_is_module_created(SLEEP_RETENTION_MODULE_802154_MAC) &&
         sleep_retention_is_module_attached(SLEEP_RETENTION_MODULE_802154_MAC);
}

// ESPHome's main loop: 16 ms is its default. In standby it would wake the CPU
// 62 times a second. Intervals, delays and Zigbee events do not wait for it.
constexpr uint32_t LOOP_MS = 16;
constexpr uint32_t STANDBY_LOOP_MS = 1000;

// Turn light sleep on or off. Light idle (power_set_idle(true)) should
// already hold, so no CPU_FREQ_MAX lock keeps the chip awake.
inline void standby_set(bool on, int max_mhz, int min_mhz) {
  Power &p = power();
  if (on == p.standby || !p.ok) return;
  p.standby = on;
  esphome::App.set_loop_interval(on ? STANDBY_LOOP_MS : LOOP_MS);
  if (on) {
    g_knob_woke = false;
    g_touch_woke = false;
    g_sleep_count = 0;
    g_slept_us = 0;
    g_standby_since_ms = esphome::millis();
    esp_sleep_enable_ext1_wakeup_io(KNOB_WAKE_MASK, ESP_EXT1_WAKEUP_ANY_LOW);
    // A tap wakes it too. Without this the CPU only saw the INT pulse if it
    // happened to be awake (Zigbee poll): the first tap was often lost.
    // The touchscreen driver's interrupt is masked meanwhile: a level
    // interrupt would fire for as long as INT stays low. Wake-up does not
    // need it (the light-sleep exit callback sees the GPIO cause).
    gpio_intr_disable(TOUCH_WAKE_PIN);
    if (gpio_wakeup_enable(TOUCH_WAKE_PIN, GPIO_INTR_LOW_LEVEL) == ESP_OK)
      esp_sleep_enable_gpio_wakeup();
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
    static bool cbs = false;
    if (!cbs) {
      esp_pm_sleep_cbs_register_config_t c = {};
      c.exit_cb = on_light_sleep_exit;
      const esp_err_t r = esp_pm_light_sleep_register_cbs(&c);
      cbs = r == ESP_OK;
      if (!cbs) ESP_LOGW(POWER_TAG, "Light sleep callbacks: %s", esp_err_to_name(r));
    }
#endif
  }
  esp_pm_config_t cfg = {};
  cfg.max_freq_mhz = max_mhz;
  cfg.min_freq_mhz = min_mhz;
  cfg.light_sleep_enable = on;
  esp_err_t e = esp_pm_configure(&cfg);
  if (e != ESP_OK) ESP_LOGW(POWER_TAG, "Light sleep %s failed: %s", on ? "on" : "off", esp_err_to_name(e));
  if (!on) {
    esp_sleep_disable_ext1_wakeup_io(KNOB_WAKE_MASK);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
    gpio_wakeup_disable(TOUCH_WAKE_PIN);
    // gpio_wakeup_enable made it a level interrupt: back to the touchscreen
    // driver's falling edge.
    gpio_set_intr_type(TOUCH_WAKE_PIN, GPIO_INTR_NEGEDGE);
    gpio_intr_enable(TOUCH_WAKE_PIN);
    // ext1 moved the knob lines to the RTC mux: back to the GPIO matrix
    // (PCNT).
    rtc_gpio_deinit(GPIO_NUM_6);
    rtc_gpio_deinit(GPIO_NUM_7);
  }
}

// Spike: the power-management lock table (CONFIG_PM_PROFILING), captured at
// the end of standby and logged once Wi-Fi is back.
inline std::string &pm_locks_text() {
  static std::string t;
  return t;
}

#if CONFIG_PM_PROFILING
extern "C" FILE *open_memstream(char **, size_t *);  // newlib, hidden by strict C++
#endif

inline void pm_locks_capture() {
#if CONFIG_PM_PROFILING
  char *buf = nullptr;
  size_t len = 0;
  FILE *f = open_memstream(&buf, &len);
  if (f == nullptr) return;
  esp_pm_dump_locks(f);
  fclose(f);
  pm_locks_text().assign(buf, len);
  free(buf);
#endif
}

inline void pm_locks_log() {
  const std::string &t = pm_locks_text();
  size_t start = 0;
  while (start < t.size()) {
    size_t end = t.find('\n', start);
    if (end == std::string::npos) end = t.size();
    if (end > start) ESP_LOGI(POWER_TAG, "pm: %s", t.substr(start, end - start).c_str());
    start = end + 1;
  }
}

// How much of the standby went to light sleep, for a log line and the
// "Standby" text sensor (HA gets it once Wi-Fi is back).
inline std::string standby_report(const char *why) {
  const uint32_t total_ms = esphome::millis() - g_standby_since_ms;
  const uint32_t slept_ms = (uint32_t) (g_slept_us / 1000);
  char buf[128];
  snprintf(buf, sizeof buf, "%s after %u s: %u sleeps (%u/s), %u %% asleep", why, (unsigned) (total_ms / 1000),
           (unsigned) g_sleep_count, (unsigned) (total_ms ? (uint64_t) g_sleep_count * 1000 / total_ms : 0), (unsigned) (total_ms ? (uint64_t) slept_ms * 100 / total_ms : 0));
  ESP_LOGI(POWER_TAG, "Standby ended, %s", buf);
  return buf;
}

// The report of a standby that ended in deep sleep: Wi-Fi is off then, so it
// waits in RTC memory (kept through deep sleep, cleared by any other reset)
// for the next boot to publish it.
static RTC_DATA_ATTR char rtc_standby_report[240];

inline void standby_report_keep(float volts, const std::string &parts) {
  snprintf(rtc_standby_report, sizeof rtc_standby_report, "%s, %.2f V, %s", standby_report("deep sleep").c_str(), volts,
           parts.c_str());
}

// The kept report, once ("" if there is none).
inline std::string standby_report_take() {
  const std::string r(rtc_standby_report);
  rtc_standby_report[0] = '\0';
  return r;
}

// ---- last Spotify device, kept in RTC memory through deep sleep (lost on
// power-off), for resuming after Spotify dropped the session.
// Set before an empty-battery deep sleep, kept through it.
static RTC_DATA_ATTR bool rtc_battery_empty = false;
inline bool &battery_empty_flag() { return rtc_battery_empty; }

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
// Lines to the display and touch controllers. Both stay powered in deep
// sleep, where unheld pins float: a floating reset can restart a sleeping
// chip, floating inputs cost current. Idle level: chip select and resets
// high, clock and data low.
constexpr gpio_num_t TOUCH_RESET_PIN = GPIO_NUM_9;
constexpr gpio_num_t I2C_SCL_PIN = GPIO_NUM_10;
constexpr gpio_num_t I2C_SDA_PIN = GPIO_NUM_11;
struct HeldPin {
  gpio_num_t pin;
  uint32_t level;
};
constexpr HeldPin SLEEP_PINS[] = {
    {GPIO_NUM_13, 1},      // LCD CS: first, so the display ignores the rest
    {GPIO_NUM_18, 1},      // LCD reset
    {TOUCH_RESET_PIN, 1},  // touch reset
    {GPIO_NUM_12, 0},      // LCD clock
    {GPIO_NUM_14, 0}, {GPIO_NUM_15, 0}, {GPIO_NUM_16, 0}, {GPIO_NUM_17, 0},  // LCD data
};

// True when this boot is a timer wake-up (a quiet check-in).
inline bool woke_by_timer() { return esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER; }

// Early at boot: let LEDC drive the backlight pin again.
// ext1 leaves the knob lines on the RTC mux: back to the GPIO matrix (PCNT).
inline void unused_pins_low();
inline void power_boot_release() {
  unused_pins_low();
  gpio_hold_dis(BACKLIGHT_PIN);
  for (const HeldPin &p : SLEEP_PINS) gpio_hold_dis(p.pin);
  rtc_gpio_deinit(GPIO_NUM_6);
  rtc_gpio_deinit(GPIO_NUM_7);
}

// Sound is not used. The DAC's supply cannot be switched off (its regulator's
// enable is tied to its input), but it powers itself down while its clocks
// stand still, and so does the microphone. Floating lines could look like
// clocks, so hold them low, also through light and deep sleep.
inline void unused_pins_low() {
  // DAC WS, DIN, BCK; microphone clock; SD memory clock (media_knob_sd.h).
  for (const gpio_num_t pin : {GPIO_NUM_51, GPIO_NUM_52, GPIO_NUM_53, GPIO_NUM_39, GPIO_NUM_24}) {
    gpio_hold_dis(pin);
    gpio_reset_pin(pin);
    gpio_set_level(pin, 0);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    if (gpio_hold_en(pin) != ESP_OK) ESP_LOGW(POWER_TAG, "GPIO%d not held low", (int) pin);
  }
}

// Touch controller (CST816D) to its real sleep mode; only a reset ends it,
// which the driver does at boot. Touch cannot wake deep sleep anyway. Reset
// it first, so it starts from a known state, then send the command. Sent soon
// after the reset, it only takes effect once the chip has started (measured:
// still answering 20 ms later, silent after 200 ms). Asleep it no longer
// answers on I2C. Returns the result for the report.
constexpr uint8_t TOUCH_CHIP_ID = 0xA7, TOUCH_SLEEP = 0xE5;
template<typename Touch> inline const char *touch_sleep(Touch *touch) {
  uint8_t id = 0;
  bool found = false;
  for (int attempt = 0; attempt < 3; attempt++) {
    gpio_set_level(TOUCH_RESET_PIN, 0);
    esphome::delay(10);
    gpio_set_level(TOUCH_RESET_PIN, 1);
    esphome::delay(200);
    if (!touch->read_byte(TOUCH_CHIP_ID, &id) || !touch->write_byte(TOUCH_SLEEP, 0x03)) continue;
    found = true;
    esphome::delay(200);
    if (!touch->read_byte(TOUCH_CHIP_ID, &id)) return "touch asleep";
  }
  ESP_LOGW(POWER_TAG, "Touch controller not put to sleep");
  return found ? "touch still answers" : "touch not found";
}

// Right before deep_sleep.enter (which adds the timer): wake on the knob,
// keep the backlight off, touch controller asleep. The display must already
// be asleep (panel_sleep) and LVGL paused. Returns the state of the parts that
// stay powered, for the Standby report.
template<typename Touch, typename Haptic>
inline std::string power_prepare_deep_sleep(Touch *touch, Haptic *haptic) {
  // From standby: light sleep off, and no touch wake-up left behind.
  standby_set(false, 320, 40);
  esp_err_t e = esp_sleep_enable_ext1_wakeup_io(KNOB_WAKE_MASK, ESP_EXT1_WAKEUP_ANY_LOW);
  if (e != ESP_OK) ESP_LOGW(POWER_TAG, "Knob wake-up not set: %s", esp_err_to_name(e));
  // Take the pin from LEDC and drive it low first: the hold freezes whatever
  // level it has, and at 100 % brightness that is high.
  gpio_set_level(BACKLIGHT_PIN, 0);
  gpio_set_direction(BACKLIGHT_PIN, GPIO_MODE_OUTPUT);
  gpio_hold_en(BACKLIGHT_PIN);
  std::string parts = touch_sleep(touch);
  parts += haptic->confirm_standby() ? ", haptic asleep" : ", haptic NOT asleep";
  // A chip holding a line low would draw 1.5 mA through its 2.2k pull-up.
  if (!gpio_get_level(I2C_SCL_PIN) || !gpio_get_level(I2C_SDA_PIN)) parts += ", I2C line LOW";
  parts += std::string(", ") + sd_text();
  for (const HeldPin &p : SLEEP_PINS) {
    gpio_set_level(p.pin, p.level);
    gpio_reset_pin(p.pin);  // from SPI back to a plain GPIO, pulled up
    gpio_set_level(p.pin, p.level);
    gpio_set_direction(p.pin, GPIO_MODE_OUTPUT);
    if (gpio_hold_en(p.pin) != ESP_OK) parts += ", GPIO" + std::to_string((int) p.pin) + " NOT held";
  }
  // A dip on its reset line above would have woken the touch controller.
  uint8_t id = 0;
  esphome::delay(200);
  if (touch->read_byte(TOUCH_CHIP_ID, &id)) parts += ", touch AWAKE after pin hold";
  ESP_LOGI(POWER_TAG, "Before deep sleep: %s", parts.c_str());
  return parts;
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

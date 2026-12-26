#pragma once
// mDNS runs a 100 ms esp_timer for as long as it is started, also with Wi-Fi
// off: in standby it ended a light sleep ten times a second. The library has
// no call to pause it, and stopping mDNS would lose the announcement that
// lets Home Assistant reconnect quickly. So the linker wrap below
// (common/zigbee.yaml) keeps the timer's handle, and standby stops the timer.

#include <cstring>

#include "esp_timer.h"
#include "esphome/core/log.h"
#include "sdkconfig.h"

namespace media_knob {

inline esp_timer_handle_t g_mdns_timer = nullptr;

inline void mdns_timer_run(bool run) {
  if (g_mdns_timer == nullptr) {
    ESP_LOGW("power", "mDNS timer not found");
    return;
  }
  const esp_err_t e = run ? esp_timer_start_periodic(g_mdns_timer, CONFIG_MDNS_TIMER_PERIOD_MS * 1000ULL)
                          : esp_timer_stop(g_mdns_timer);
  // Invalid state: it already ran, or was already stopped.
  if (e != ESP_OK && e != ESP_ERR_INVALID_STATE)
    ESP_LOGW("power", "mDNS timer %s: %s", run ? "start" : "stop", esp_err_to_name(e));
}

}  // namespace media_knob

extern "C" esp_err_t __real_esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out);

extern "C" esp_err_t __wrap_esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out) {
  const esp_err_t e = __real_esp_timer_create(args, out);
  if (e == ESP_OK && args->name != nullptr && strcmp(args->name, "mdns_timer") == 0) media_knob::g_mdns_timer = *out;
  return e;
}

#pragma once
// ESP-IDF 6.1.0 bug: when a sleepy Zigbee device finishes a frame, the
// 802.15.4 interrupt calls esp_phy_disable(), which takes a mutex. If Wi-Fi or
// the PLL timer holds it at that moment, the chip aborts. These link-time
// wrappers (common/zigbee.yaml) let a task do that shutdown instead.
//
// The driver thinks RF is off as soon as the interrupt returns, so a close can
// still be waiting when the next frame starts: `want` decides, `on` is the
// real state (only touched under `lock`, never by the interrupt).

#include <sys/lock.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include "esp_ieee802154.h"
#include "esp_phy_init.h"
#include "esp_private/phy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/timers.h"

extern "C" {
void __real_esp_phy_enable(esp_phy_modem_t modem);
void __real_esp_phy_disable(esp_phy_modem_t modem);
}

namespace media_knob {

struct PhyFix {
  _lock_t lock{};
  bool on{false};
  std::atomic<bool> want{false};
  // Proof counters
  std::atomic<uint32_t> deferred{0};     // closes handed to the timer task
  std::atomic<uint32_t> would_abort{0};  // mutex was held: stock IDF aborts here
  std::atomic<uint32_t> lost{0};         // timer queue full (RF on until next frame)
  std::atomic<uint32_t> reused{0};       // next frame came before the close ran
  std::atomic<uint32_t> raced{0};        // a frame started without asking for RF
  char holder[configMAX_TASK_NAME_LEN]{};  // last task that held the mutex
};
inline PhyFix g_phy_fix;

inline void phy_fix_close(void *, uint32_t) {
  PhyFix &f = g_phy_fix;
  _lock_acquire(&f.lock);
  if (f.on && !f.want.load()) {
    if (esp_ieee802154_get_state() != ESP_IEEE802154_RADIO_SLEEP) {
      f.raced.fetch_add(1);  // in use: leave RF on, the next frame closes it
    } else {
      __real_esp_phy_disable(PHY_MODEM_IEEE802154);
      f.on = false;
      // Upstream race: a transmit that read "RF is on" just before the interrupt.
      if (esp_ieee802154_get_state() != ESP_IEEE802154_RADIO_SLEEP) {
        f.raced.fetch_add(1);
        __real_esp_phy_enable(PHY_MODEM_IEEE802154);
        f.on = true;
      }
    }
  }
  _lock_release(&f.lock);
}

inline std::string phy_fix_report() {
  PhyFix &f = g_phy_fix;
  char buf[128];
  snprintf(buf, sizeof buf, "%u saved (%s), %u deferred, %u reused, %u raced, %u lost",
           (unsigned) f.would_abort.load(), f.holder[0] ? f.holder : "-", (unsigned) f.deferred.load(),
           (unsigned) f.reused.load(), (unsigned) f.raced.load(), (unsigned) f.lost.load());
  return buf;
}

}  // namespace media_knob

extern "C" void __wrap_esp_phy_enable(esp_phy_modem_t modem) {
  if (modem != PHY_MODEM_IEEE802154) {
    __real_esp_phy_enable(modem);
    return;
  }
  auto &f = media_knob::g_phy_fix;
  _lock_acquire(&f.lock);
  f.want.store(true);
  if (f.on) {
    f.reused.fetch_add(1);
  } else {
    __real_esp_phy_enable(modem);
    f.on = true;
  }
  _lock_release(&f.lock);
}

extern "C" void __wrap_esp_phy_disable(esp_phy_modem_t modem) {
  if (modem != PHY_MODEM_IEEE802154) {
    __real_esp_phy_disable(modem);
    return;
  }
  auto &f = media_knob::g_phy_fix;
  f.want.store(false);
  if (xPortCanYield()) {
    _lock_acquire(&f.lock);
    if (f.on) {
      __real_esp_phy_disable(modem);
      f.on = false;
    }
    _lock_release(&f.lock);
    return;
  }
  f.deferred.fetch_add(1);
  if (auto mutex = reinterpret_cast<SemaphoreHandle_t>(phy_get_lock())) {
    if (TaskHandle_t t = xSemaphoreGetMutexHolderFromISR(mutex)) {
      f.would_abort.fetch_add(1);
      strlcpy(f.holder, pcTaskGetName(t), sizeof f.holder);
    }
  }
  BaseType_t woken = pdFALSE;
  if (xTimerPendFunctionCallFromISR(media_knob::phy_fix_close, nullptr, 0, &woken) != pdPASS) f.lost.fetch_add(1);
  if (woken) portYIELD_FROM_ISR();
}

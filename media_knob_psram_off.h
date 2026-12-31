#pragma once
// ESP-IDF 6.1.0 leaves the PSRAM supply (the chip's own LDO) on in deep sleep
// on the ESP32-S31; 6.1.1 switches it off, as 6.1.0 does on the ESP32-P4. Same
// change as a link-time wrapper (--wrap=pmu_sleep_start in media-knob.yaml).
// Remove it when the build moves to IDF 6.1.1 or later.
//
// This is the last step before sleep: it must stay in internal RAM and use no
// PSRAM. The boot switches the supply on again before it sets up the PSRAM.

#include <cstdint>
#include "esp_attr.h"
#include "sdkconfig.h"
#include "hal/ldo_ll.h"

extern "C" uint32_t __real_pmu_sleep_start(uint32_t wakeup_opt, uint32_t reject_opt, uint32_t lslp_mem_inf_fpu,
                                           bool dslp);

extern "C" IRAM_ATTR uint32_t __wrap_pmu_sleep_start(uint32_t wakeup_opt, uint32_t reject_opt,
                                                     uint32_t lslp_mem_inf_fpu, bool dslp) {
#if CONFIG_SPIRAM && CONFIG_ESP_LDO_RESERVE_PSRAM
  if (dslp) ldo_ll_enable(LDO_ID2UNIT(CONFIG_ESP_LDO_CHAN_PSRAM_DOMAIN), false);
#endif
  const uint32_t r = __real_pmu_sleep_start(wakeup_opt, reject_opt, lslp_mem_inf_fpu, dslp);
#if CONFIG_SPIRAM && CONFIG_ESP_LDO_RESERVE_PSRAM
  // Only reached if the sleep was refused.
  if (dslp) ldo_ll_enable(LDO_ID2UNIT(CONFIG_ESP_LDO_CHAN_PSRAM_DOMAIN), true);
#endif
  return r;
}

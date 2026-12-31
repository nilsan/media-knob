#pragma once
// The board has an SD memory chip (480 MB) that is always powered and that
// nothing here uses. An SD card may only reach its low standby current after
// it has been identified, so do that once per power-on: the SD start-up
// commands, bit-banged on CLK and CMD. Its contents are never read or written.
// Afterwards CLK is held low (power_boot_release does that at every boot).

#include <cstdint>
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "media_knob_logic.h"

namespace media_knob {

constexpr gpio_num_t SD_CLK_PIN = GPIO_NUM_24;
constexpr gpio_num_t SD_CMD_PIN = GPIO_NUM_25;

enum SdState : uint8_t { SD_UNKNOWN = 0, SD_STANDBY = 1, SD_NONE = 2, SD_NOT_READY = 3 };
// Kept through deep sleep (the chip stays powered), cleared by other resets.
static RTC_DATA_ATTR uint8_t rtc_sd_state = SD_UNKNOWN;

inline const char *sd_text() {
  static const char *const names[] = {"card not checked", "card in standby", "no card", "card not ready"};
  return names[rtc_sd_state <= 3 ? rtc_sd_state : 0];
}

inline void sd_out(int bit) {
  gpio_set_level(SD_CLK_PIN, 0);
  gpio_set_level(SD_CMD_PIN, bit);
  esp_rom_delay_us(2);
  gpio_set_level(SD_CLK_PIN, 1);
  esp_rom_delay_us(2);
}

inline int sd_in() {
  gpio_set_level(SD_CLK_PIN, 0);
  esp_rom_delay_us(2);
  const int bit = gpio_get_level(SD_CMD_PIN);
  gpio_set_level(SD_CLK_PIN, 1);
  esp_rom_delay_us(2);
  return bit;
}

// Send a command; `bits` is the answer's length (0 = none). True if answered.
inline bool sd_cmd(uint8_t index, uint32_t arg, int bits, uint8_t *answer) {
  uint8_t frame[6];
  sd_frame(index, arg, frame);
  gpio_set_level(SD_CMD_PIN, 1);
  gpio_set_direction(SD_CMD_PIN, GPIO_MODE_INPUT_OUTPUT);
  for (int i = 0; i < 8; i++) sd_out(1);
  for (const uint8_t v : frame)
    for (int b = 7; b >= 0; b--) sd_out((v >> b) & 1);
  gpio_set_direction(SD_CMD_PIN, GPIO_MODE_INPUT);  // 10k pull-up on the board
  if (bits != 0) {
    int wait = 0;
    while (sd_in())
      if (++wait > 200) return false;
    for (int i = 0; i < bits / 8; i++) answer[i] = 0;
    for (int i = 1; i < bits; i++)
      if (sd_in()) answer[i / 8] |= 0x80 >> (i % 8);
  }
  for (int i = 0; i < 8; i++) sd_in();
  return true;
}

inline SdState sd_identify() {
  uint8_t r[17];
  for (int i = 0; i < 100; i++) sd_out(1);
  sd_cmd(0, 0, 0, r);                              // reset
  const bool v2 = sd_cmd(8, 0x1AA, 48, r);         // 2.7-3.6 V
  bool ready = false, any = false;
  for (int n = 0; n < 60 && !ready; n++) {
    if (!sd_cmd(55, 0, 48, r)) {
      if (!any && n >= 3) return SD_NONE;
      continue;
    }
    any = true;
    ready = sd_cmd(41, v2 ? 0x40FF8000 : 0x00FF8000, 48, r) && (r[1] & 0x80);
    if (!ready) esphome::delay(15);
  }
  // Identification, then an address: the card is now in stand-by state.
  return ready && sd_cmd(2, 0, 136, r) && sd_cmd(3, 0, 48, r) ? SD_STANDBY : SD_NOT_READY;
}

// Once per power-on.
inline void sd_to_standby() {
  if (rtc_sd_state == SD_STANDBY || rtc_sd_state == SD_NONE) return;
  const uint32_t start = esphome::millis();
  gpio_hold_dis(SD_CLK_PIN);
  gpio_reset_pin(SD_CMD_PIN);
  gpio_set_level(SD_CLK_PIN, 0);
  gpio_set_direction(SD_CLK_PIN, GPIO_MODE_OUTPUT);
  rtc_sd_state = sd_identify();
  gpio_set_level(SD_CLK_PIN, 0);
  gpio_hold_en(SD_CLK_PIN);
  gpio_set_direction(SD_CMD_PIN, GPIO_MODE_INPUT);
  ESP_LOGI("power", "SD memory: %s (%u ms)", sd_text(), (unsigned) (esphome::millis() - start));
}

}  // namespace media_knob

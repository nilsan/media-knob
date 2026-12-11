#include "knob_pcnt.h"
#include "esphome/core/log.h"

namespace esphome {
namespace knob_pcnt {

static const char *const TAG = "knob_pcnt";

bool KnobPcnt::make_unit_(int pin, pcnt_unit_handle_t *unit) {
  pcnt_unit_config_t ucfg = {};
  ucfg.low_limit = -1;
  ucfg.high_limit = ::knob_pcnt_logic::kPcntLimit;
  esp_err_t err = pcnt_new_unit(&ucfg, unit);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "pcnt_new_unit(GPIO%d): %s", pin, esp_err_to_name(err));
    return false;
  }
  if (this->glitch_ns_ > 0) {
    pcnt_glitch_filter_config_t fcfg = {};
    fcfg.max_glitch_ns = this->glitch_ns_;
    err = pcnt_unit_set_glitch_filter(*unit, &fcfg);
    if (err != ESP_OK)
      ESP_LOGW(TAG, "glitch filter on GPIO%d: %s", pin, esp_err_to_name(err));
  }
  pcnt_chan_config_t ccfg = {};
  ccfg.edge_gpio_num = pin;
  ccfg.level_gpio_num = -1;
  pcnt_channel_handle_t chan = nullptr;
  err = pcnt_new_channel(*unit, &ccfg, &chan);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "pcnt_new_channel(GPIO%d): %s", pin, esp_err_to_name(err));
    return false;
  }
  // One detent = one low pulse: count falling edges only.
  pcnt_channel_set_edge_action(chan, PCNT_CHANNEL_EDGE_ACTION_HOLD,
                               PCNT_CHANNEL_EDGE_ACTION_INCREASE);
  pcnt_unit_enable(*unit);
  pcnt_unit_clear_count(*unit);
  pcnt_unit_start(*unit);
  return true;
}

void KnobPcnt::setup() {
  if (!this->make_unit_(this->pin_up_, &this->up_) ||
      !this->make_unit_(this->pin_down_, &this->down_)) {
    this->mark_failed();
    return;
  }
  this->publish_state(0);
}

void KnobPcnt::loop() {
  int up = 0, down = 0;
  pcnt_unit_get_count(this->up_, &up);
  pcnt_unit_get_count(this->down_, &down);
  const int before = this->count_.position();
  if (!this->count_.update(up, down)) return;
  const int after = this->count_.position();
  this->publish_state(after);
  for (int i = before; i < after; i++) this->cw_cb_.call();
  for (int i = after; i < before; i++) this->ccw_cb_.call();
}

void KnobPcnt::suspend() {
  // No counter reads while suspended: get_count takes the PCNT spinlock,
  // which timed out in light sleep (crash in loop()).
  this->disable_loop();
  if (this->up_) pcnt_unit_disable(this->up_);
  if (this->down_) pcnt_unit_disable(this->down_);
}

void KnobPcnt::resume() {
  if (this->up_) pcnt_unit_enable(this->up_);
  if (this->down_) pcnt_unit_enable(this->down_);
  this->enable_loop();
}

void KnobPcnt::dump_config() {
  LOG_SENSOR("", "Knob (PCNT)", this);
  ESP_LOGCONFIG(TAG, "  Up pin: GPIO%d, down pin: GPIO%d, glitch filter: %u ns",
                this->pin_up_, this->pin_down_, (unsigned) this->glitch_ns_);
}

}  // namespace knob_pcnt
}  // namespace esphome

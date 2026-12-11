#pragma once
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "driver/pulse_cnt.h"
#include "knob_pcnt_logic.h"

namespace esphome {
namespace knob_pcnt {

using ::knob_pcnt_logic::KnobCount;

class KnobPcnt : public sensor::Sensor, public Component {
 public:
  void set_pins(int up, int down) {
    pin_up_ = up;
    pin_down_ = down;
  }
  void set_glitch_ns(uint32_t ns) { glitch_ns_ = ns; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  // Release the units' power-management (APB) lock so the chip can light
  // sleep, and take it again. The counters keep their values.
  void suspend();
  void resume();

  void add_on_clockwise_callback(std::function<void()> &&cb) { this->cw_cb_.add(std::move(cb)); }
  void add_on_anticlockwise_callback(std::function<void()> &&cb) { this->ccw_cb_.add(std::move(cb)); }

 protected:
  bool make_unit_(int pin, pcnt_unit_handle_t *unit);

  int pin_up_{-1};
  int pin_down_{-1};
  uint32_t glitch_ns_{10000};
  pcnt_unit_handle_t up_{nullptr};
  pcnt_unit_handle_t down_{nullptr};
  KnobCount count_;
  CallbackManager<void()> cw_cb_;
  CallbackManager<void()> ccw_cb_;
};

class ClockwiseTrigger : public Trigger<> {
 public:
  explicit ClockwiseTrigger(KnobPcnt *parent) {
    parent->add_on_clockwise_callback([this]() { this->trigger(); });
  }
};

class AnticlockwiseTrigger : public Trigger<> {
 public:
  explicit AnticlockwiseTrigger(KnobPcnt *parent) {
    parent->add_on_anticlockwise_callback([this]() { this->trigger(); });
  }
};

}  // namespace knob_pcnt
}  // namespace esphome

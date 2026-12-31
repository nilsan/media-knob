#pragma once

#include <vector>

#include "esphome/components/i2c/i2c.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"

#include "drv2605_logic.h"

namespace esphome {
namespace drv2605 {

using drv2605_logic::Actuator;
using drv2605_logic::SeqItem;

class DRV2605Component : public Component, public i2c::I2CDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_enable_pin(GPIOPin *pin) { this->enable_pin_ = pin; }
  void set_actuator(Actuator a) { this->config_.actuator = a; }
  void set_library(uint8_t lib) { this->config_.library = lib; }
  void set_rated_voltage(float v) { this->config_.rated_voltage = v; }
  void set_overdrive_clamp(float v) { this->config_.overdrive_clamp = v; }
  void set_lra_frequency(float hz) { this->config_.lra_frequency = hz; }
  void set_auto_calibrate(bool b) { this->auto_calibrate_ = b; }
  void set_calibration(uint8_t comp, uint8_t bemf, uint8_t gain) {
    this->config_.has_calibration = true;
    this->config_.cal_compensation = comp;
    this->config_.cal_back_emf = bemf;
    this->config_.cal_back_emf_gain = gain;
  }

  /// Play one ROM effect (1..123). Returns immediately; the chip plays it.
  void play(uint8_t effect);
  /// Play up to 8 slots of effects and waits.
  void play_sequence(const SeqItem *items, size_t count);
  void play_sequence(const std::vector<SeqItem> &items) { this->play_sequence(items.data(), items.size()); }
  /// Stop playback (sequence or RTP) and return to internal-trigger mode.
  void stop();
  /// Low-power standby (about 4 uA instead of 0.5 mA); the next play leaves it.
  void standby();
  /// Write standby again and read it back. True if the chip confirms it.
  bool confirm_standby();
  /// Real-time playback: constant drive at level 0..1 until stop() or the next play().
  void set_rtp(float level);
  /// Start a non-blocking auto-calibration; results are logged.
  void calibrate();
  bool is_calibrating() const { return this->calibrating_; }

 protected:
  bool write_reg_(uint8_t reg, uint8_t value);
  bool apply_(const drv2605_logic::RegUpdate &u);
  bool set_mode_(uint8_t mode);
  bool ready_(const char *what);
  bool init_chip_();
  void finish_calibration_(bool timed_out);

  drv2605_logic::Config config_{};
  GPIOPin *enable_pin_{nullptr};
  bool auto_calibrate_{false};
  bool calibrating_{false};
  bool initialized_{false};
  uint32_t init_attempts_{0};
  uint32_t cal_started_ms_{0};
  uint32_t cal_last_poll_ms_{0};
  uint8_t status_{0};
  uint8_t mode_{0xFF};  // last MODE written, 0xFF = unknown
};

template<typename... Ts> class PlayAction : public Action<Ts...>, public Parented<DRV2605Component> {
 public:
  TEMPLATABLE_VALUE(uint8_t, effect)
  void play(const Ts &...x) override { this->parent_->play(this->effect_.value(x...)); }
};

template<typename... Ts> class PlaySequenceAction : public Action<Ts...>, public Parented<DRV2605Component> {
 public:
  void add_effect(uint8_t effect) { this->items_.push_back(SeqItem{false, effect}); }
  void add_wait(uint16_t ms) { this->items_.push_back(SeqItem{true, ms}); }
  void play(const Ts &...x) override { this->parent_->play_sequence(this->items_); }

 protected:
  std::vector<SeqItem> items_;
};

template<typename... Ts> class StopAction : public Action<Ts...>, public Parented<DRV2605Component> {
 public:
  void play(const Ts &...x) override { this->parent_->stop(); }
};

template<typename... Ts> class SetRtpAction : public Action<Ts...>, public Parented<DRV2605Component> {
 public:
  TEMPLATABLE_VALUE(float, level)
  void play(const Ts &...x) override { this->parent_->set_rtp(this->level_.value(x...)); }
};

template<typename... Ts> class CalibrateAction : public Action<Ts...>, public Parented<DRV2605Component> {
 public:
  void play(const Ts &...x) override { this->parent_->calibrate(); }
};

}  // namespace drv2605
}  // namespace esphome

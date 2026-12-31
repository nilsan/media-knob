#include "drv2605.h"

#include "esphome/core/log.h"

namespace esphome {
namespace drv2605 {

namespace L = drv2605_logic;

static const char *const TAG = "drv2605";
static const uint32_t CAL_POLL_MS = 50;
static const uint32_t CAL_TIMEOUT_MS = 3000;
static const uint32_t INIT_RETRY_MS = 500;
static const uint32_t INIT_RETRIES = 20;  // 10 s

void DRV2605Component::setup() {
  if (this->enable_pin_ != nullptr) {
    this->enable_pin_->setup();
    this->enable_pin_->digital_write(true);
    delayMicroseconds(500);  // EN high -> I2C ready (datasheet: 250 us)
  }

  if (this->init_chip_()) return;
  // After a soft reset (OTA, rollback) the chip has been seen not to answer
  // the first read although it is fine after a power cycle: retry for a
  // while before giving up instead of failing on one attempt.
  ESP_LOGW(TAG, "No answer at 0x%02X yet, retrying", this->address_);
  this->set_interval("init", INIT_RETRY_MS, [this]() {
    if (this->init_chip_()) {
      ESP_LOGI(TAG, "Answered after %u retries", (unsigned) this->init_attempts_);
      this->cancel_interval("init");
    } else if (++this->init_attempts_ >= INIT_RETRIES) {
      ESP_LOGE(TAG, "No DRV2605 answering at 0x%02X", this->address_);
      this->cancel_interval("init");
      this->mark_failed();
    }
  });
}

bool DRV2605Component::init_chip_() {
  if (!this->read_byte(L::REG_STATUS, &this->status_)) return false;
  ESP_LOGD(TAG, "Status 0x%02X: %s (device id %u)", this->status_, L::chip_name(this->status_),
           L::device_id(this->status_));
  if (!L::has_rom_library(this->status_))
    ESP_LOGW(TAG, "%s has no ROM effect library; effects will not play", L::chip_name(this->status_));
  if (!L::library_supported(this->config_.library, this->status_))
    ESP_LOGW(TAG, "Library %u is not available on %s", this->config_.library, L::chip_name(this->status_));

  L::RegUpdate updates[L::MAX_INIT_UPDATES];
  size_t n = L::build_init(this->config_, updates, L::MAX_INIT_UPDATES);
  for (size_t i = 0; i < n; i++) {
    if (!this->apply_(updates[i])) {
      ESP_LOGW(TAG, "Init write to register 0x%02X failed", updates[i].reg);
      return false;
    }
  }
  this->mode_ = L::MODE_INTERNAL_TRIGGER;
  this->initialized_ = true;

  if (this->auto_calibrate_) {
    this->calibrate();
  } else {
    this->disable_loop();
  }
  return true;
}

void DRV2605Component::dump_config() {
  ESP_LOGCONFIG(TAG, "DRV2605:");
  LOG_I2C_DEVICE(this);
  LOG_PIN("  Enable Pin: ", this->enable_pin_);
  if (this->is_failed()) {
    ESP_LOGE(TAG, "  Communication failed");
    return;
  }
  if (!this->initialized_) {
    ESP_LOGCONFIG(TAG, "  Waiting for the chip to answer (retrying)");
    return;
  }
  ESP_LOGCONFIG(TAG,
                "  Chip: %s (status 0x%02X)\n"
                "  Actuator: %s\n"
                "  Library: %u",
                L::chip_name(this->status_), this->status_,
                this->config_.actuator == Actuator::LRA ? "LRA" : "ERM", this->config_.library);
  if (this->config_.rated_voltage > 0.0f)
    ESP_LOGCONFIG(TAG, "  Rated voltage: %.2f V", this->config_.rated_voltage);
  if (this->config_.overdrive_clamp > 0.0f)
    ESP_LOGCONFIG(TAG, "  Overdrive clamp: %.2f V", this->config_.overdrive_clamp);
  if (this->config_.lra_frequency > 0.0f)
    ESP_LOGCONFIG(TAG, "  LRA frequency: %.0f Hz", this->config_.lra_frequency);
  if (this->config_.has_calibration)
    ESP_LOGCONFIG(TAG, "  Stored calibration: comp=0x%02X bemf=0x%02X gain=%u", this->config_.cal_compensation,
                  this->config_.cal_back_emf, this->config_.cal_back_emf_gain);
}

bool DRV2605Component::write_reg_(uint8_t reg, uint8_t value) { return this->write_byte(reg, value); }

bool DRV2605Component::apply_(const L::RegUpdate &u) {
  if (u.mask == 0xFF) return this->write_reg_(u.reg, u.value);
  uint8_t cur;
  if (!this->read_byte(u.reg, &cur)) return false;
  return this->write_reg_(u.reg, L::apply_update(cur, u));
}

bool DRV2605Component::set_mode_(uint8_t mode) {
  if (this->mode_ == mode) return true;
  if (!this->write_reg_(L::REG_MODE, mode)) {
    this->mode_ = 0xFF;
    return false;
  }
  this->mode_ = mode;
  return true;
}

bool DRV2605Component::ready_(const char *what) {
  if (this->is_failed()) return false;
  if (!this->initialized_) {
    ESP_LOGD(TAG, "Ignoring %s: chip not initialised yet", what);
    return false;
  }
  if (this->calibrating_) {
    ESP_LOGW(TAG, "Ignoring %s during auto-calibration", what);
    return false;
  }
  return true;
}

void DRV2605Component::play(uint8_t effect) {
  SeqItem item{false, effect};
  this->play_sequence(&item, 1);
}

void DRV2605Component::play_sequence(const SeqItem *items, size_t count) {
  if (!this->ready_("play")) return;
  uint8_t seq[L::SEQ_SLOTS];
  size_t n = L::encode_sequence(items, count, seq);
  if (n == 0) {
    ESP_LOGW(TAG, "Nothing to play (effect ids must be 1..%u)", L::MAX_EFFECT);
    return;
  }
  // Stop, load, GO: a GO during playback would be ignored (see build_playback).
  L::ByteWrite writes[L::MAX_PLAY_WRITES];
  size_t w = L::build_playback(seq, n, writes);
  bool ok = this->set_mode_(L::MODE_INTERNAL_TRIGGER);
  for (size_t i = 0; ok && i < w; i++) ok = this->write_reg_(writes[i].reg, writes[i].value);
  if (!ok) {
    ESP_LOGW(TAG, "I2C write failed while starting playback");
    return;
  }
  ESP_LOGV(TAG, "Playing %u slot(s), first 0x%02X", (unsigned) n, seq[0]);
}

void DRV2605Component::stop() {
  if (!this->ready_("stop")) return;
  this->write_reg_(L::REG_GO, 0);
  if (this->mode_ == L::MODE_RTP) this->write_reg_(L::REG_RTP_INPUT, 0);
  this->set_mode_(L::MODE_INTERNAL_TRIGGER);
}

void DRV2605Component::standby() {
  if (!this->ready_("standby")) return;
  if (this->set_mode_(L::MODE_STANDBY))
    ESP_LOGD(TAG, "Standby");
  else
    ESP_LOGW(TAG, "I2C write failed while entering standby");
}

bool DRV2605Component::confirm_standby() {
  this->mode_ = 0xFF;  // write it even if we think it is set
  this->standby();
  uint8_t mode = 0;
  return this->read_byte(L::REG_MODE, &mode) && (mode & L::MODE_STANDBY) != 0;
}

void DRV2605Component::set_rtp(float level) {
  if (!this->ready_("set_rtp")) return;
  uint8_t v = L::rtp_from_level(level);
  if (v == 0) {
    this->stop();
    return;
  }
  // Set the amplitude before entering RTP mode so the first drive is correct.
  if (!this->write_reg_(L::REG_RTP_INPUT, v) || !this->set_mode_(L::MODE_RTP))
    ESP_LOGW(TAG, "I2C write failed while setting RTP");
}

void DRV2605Component::calibrate() {
  if (this->is_failed() || this->calibrating_) return;
  ESP_LOGI(TAG, "Starting auto-calibration (motor will buzz ~1 s)");
  this->write_reg_(L::REG_GO, 0);
  if (!this->set_mode_(L::MODE_AUTO_CALIBRATION) || !this->write_reg_(L::REG_GO, 1)) {
    ESP_LOGE(TAG, "Could not start auto-calibration");
    this->set_mode_(L::MODE_INTERNAL_TRIGGER);
    return;
  }
  this->calibrating_ = true;
  this->cal_started_ms_ = this->cal_last_poll_ms_ = millis();
  this->enable_loop();
}

void DRV2605Component::loop() {
  if (!this->calibrating_) {
    this->disable_loop();
    return;
  }
  uint32_t now = millis();
  if (now - this->cal_last_poll_ms_ < CAL_POLL_MS) return;
  this->cal_last_poll_ms_ = now;
  uint8_t go = 1;
  if (this->read_byte(L::REG_GO, &go) && (go & 0x01) == 0) {
    this->finish_calibration_(false);
  } else if (now - this->cal_started_ms_ > CAL_TIMEOUT_MS) {
    this->write_reg_(L::REG_GO, 0);
    this->finish_calibration_(true);
  }
}

void DRV2605Component::finish_calibration_(bool timed_out) {
  this->calibrating_ = false;
  uint8_t status = 0, comp = 0, bemf = 0, fb = 0;
  bool read_ok = this->read_byte(L::REG_STATUS, &status) && this->read_byte(L::REG_A_CAL_COMP, &comp) &&
                 this->read_byte(L::REG_A_CAL_BEMF, &bemf) && this->read_byte(L::REG_FEEDBACK, &fb);
  this->set_mode_(L::MODE_INTERNAL_TRIGGER);
  this->disable_loop();
  if (timed_out || !read_ok) {
    ESP_LOGE(TAG, "Auto-calibration %s", timed_out ? "timed out" : "result could not be read");
    return;
  }
  L::CalibrationResult r = L::decode_calibration(status, comp, bemf, fb);
  if (!r.ok) {
    ESP_LOGE(TAG, "Auto-calibration failed (DIAG_RESULT=1): check actuator type and voltages");
    return;
  }
  ESP_LOGI(TAG,
           "Auto-calibration OK. To skip it next boot, add:\n"
           "  calibration:\n"
           "    compensation: 0x%02X\n"
           "    back_emf: 0x%02X\n"
           "    back_emf_gain: %u",
           r.compensation, r.back_emf, r.back_emf_gain);
}

}  // namespace drv2605
}  // namespace esphome

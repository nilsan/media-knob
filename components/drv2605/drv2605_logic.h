// DRV2605 / DRV2605L register logic with no ESPHome dependency, so it can be
// unit-tested on the host (tests/run.sh). Register numbers, defaults and the
// voltage equations follow TI SLOS854D (DRV2605L datasheet, rev. D).
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace drv2605_logic {

// Register map (datasheet table 3).
enum Reg : uint8_t {
  REG_STATUS = 0x00,
  REG_MODE = 0x01,
  REG_RTP_INPUT = 0x02,
  REG_LIBRARY = 0x03,
  REG_WAVESEQ1 = 0x04,  // ..0x0B
  REG_GO = 0x0C,
  REG_RATED_VOLTAGE = 0x16,
  REG_OD_CLAMP = 0x17,
  REG_A_CAL_COMP = 0x18,
  REG_A_CAL_BEMF = 0x19,
  REG_FEEDBACK = 0x1A,
  REG_CONTROL1 = 0x1B,
  REG_CONTROL2 = 0x1C,
  REG_CONTROL3 = 0x1D,
  REG_CONTROL4 = 0x1E,
};

// MODE register values (bit 6 = STANDBY, bits 2:0 = mode).
enum Mode : uint8_t {
  MODE_INTERNAL_TRIGGER = 0x00,
  MODE_RTP = 0x05,
  MODE_AUTO_CALIBRATION = 0x07,
  MODE_STANDBY = 0x40,
};

enum class Actuator : uint8_t { ERM, LRA };

constexpr uint8_t MAX_EFFECT = 123;
constexpr uint8_t SEQ_SLOTS = 8;
constexpr uint16_t MAX_WAIT_SLOT_MS = 1270;  // 127 x 10 ms per WAIT slot
constexpr uint8_t FEEDBACK_N_ERM_LRA = 0x80;
constexpr uint8_t CONTROL3_DATA_FORMAT_RTP_UNSIGNED = 0x08;
constexpr uint8_t STATUS_DIAG_RESULT = 0x08;
constexpr uint8_t STATUS_OVER_TEMP = 0x02;
constexpr uint8_t STATUS_OC_DETECT = 0x01;

// LRA SAMPLE_TIME at its reset value (CONTROL2 = 0xF5 -> 300 us).
constexpr float LRA_SAMPLE_TIME_S = 300e-6f;

inline uint8_t device_id(uint8_t status) { return status >> 5; }

inline const char *chip_name(uint8_t status) {
  switch (device_id(status)) {
    case 3:
      return "DRV2605";
    case 4:
      return "DRV2604";
    case 6:
      return "DRV2604L";
    case 7:
      return "DRV2605L";
    default:
      return "unknown";
  }
}

// DRV2604/DRV2604L have RAM instead of the licensed ROM effect library.
inline bool has_rom_library(uint8_t status) {
  uint8_t id = device_id(status);
  return id == 3 || id == 7;
}

// Library 7 (ERM library F) exists only on the DRV2605L.
inline bool library_supported(uint8_t library, uint8_t status) {
  if (library > 7) return false;
  if (library == 7) return device_id(status) == 7;
  return true;
}

inline uint8_t clamp_u8(float v) {
  if (!(v > 0.0f)) return 0;  // also catches NaN
  if (v >= 255.0f) return 255;
  return static_cast<uint8_t>(std::lround(v));
}

// RATED_VOLTAGE register for a closed-loop drive level.
// ERM: average volts (eq. 4). LRA: RMS volts at lra_hz (eq. 5).
inline uint8_t rated_voltage_reg(Actuator a, float volts, float lra_hz) {
  if (a == Actuator::ERM) return clamp_u8(volts / 21.18e-3f);
  float k = 1.0f - (4.0f * LRA_SAMPLE_TIME_S + 300e-6f) * lra_hz;
  if (k <= 0.0f) return 0;
  return clamp_u8(volts * std::sqrt(k) / 20.58e-3f);
}

// OD_CLAMP register for a peak voltage. LRA: eq. 9. ERM: eq. 6 (open-loop
// constant); in closed loop eq. 8 lowers the real clamp by ~10 % with the
// default timing, which errs on the safe side.
inline uint8_t od_clamp_reg(Actuator a, float volts) {
  return clamp_u8(volts / (a == Actuator::LRA ? 21.22e-3f : 21.59e-3f));
}

// CONTROL1.DRIVE_TIME for an LRA: half the resonant period,
// drive_time_ms = DRIVE_TIME * 0.1 + 0.5.
inline uint8_t lra_drive_time(float lra_hz) {
  if (!(lra_hz > 0.0f)) return 0x13;
  float half_ms = 500.0f / lra_hz;
  float v = (half_ms - 0.5f) / 0.1f;
  if (v < 0.0f) return 0;
  if (v > 31.0f) return 31;
  return static_cast<uint8_t>(std::lround(v));
}

// RTP amplitude 0..1 -> RTP_INPUT with unsigned data format.
inline uint8_t rtp_from_level(float level) {
  if (!(level > 0.0f)) return 0;
  if (level >= 1.0f) return 255;
  return clamp_u8(level * 255.0f);
}

// One register update; mask 0xFF is a plain write, otherwise read-modify-write.
struct RegUpdate {
  uint8_t reg;
  uint8_t mask;
  uint8_t value;
};

inline uint8_t apply_update(uint8_t current, const RegUpdate &u) {
  return static_cast<uint8_t>((current & ~u.mask) | (u.value & u.mask));
}

struct Config {
  Actuator actuator{Actuator::LRA};
  uint8_t library{6};
  float rated_voltage{0.0f};    // <= 0: keep chip default
  float overdrive_clamp{0.0f};  // <= 0: keep chip default
  float lra_frequency{0.0f};    // <= 0: keep chip default DRIVE_TIME
  bool has_calibration{false};  // restore stored auto-calibration results
  uint8_t cal_compensation{0};
  uint8_t cal_back_emf{0};
  uint8_t cal_back_emf_gain{0};
};

constexpr size_t MAX_INIT_UPDATES = 10;

// Register updates that bring the chip from reset/standby into internal
// trigger mode configured for the actuator. Returns the number written.
inline size_t build_init(const Config &c, RegUpdate *out, size_t cap) {
  size_t n = 0;
  auto add = [&](uint8_t reg, uint8_t mask, uint8_t value) {
    if (n < cap) out[n++] = RegUpdate{reg, mask, value};
  };
  bool lra = c.actuator == Actuator::LRA;
  add(REG_MODE, 0xFF, MODE_INTERNAL_TRIGGER);  // leave standby
  if (c.rated_voltage > 0.0f) {
    float hz = c.lra_frequency > 0.0f ? c.lra_frequency : 205.0f;
    add(REG_RATED_VOLTAGE, 0xFF, rated_voltage_reg(c.actuator, c.rated_voltage, hz));
  }
  if (c.overdrive_clamp > 0.0f) add(REG_OD_CLAMP, 0xFF, od_clamp_reg(c.actuator, c.overdrive_clamp));
  add(REG_FEEDBACK, FEEDBACK_N_ERM_LRA, lra ? FEEDBACK_N_ERM_LRA : 0);
  if (lra && c.lra_frequency > 0.0f) add(REG_CONTROL1, 0x1F, lra_drive_time(c.lra_frequency));
  add(REG_CONTROL3, CONTROL3_DATA_FORMAT_RTP_UNSIGNED, CONTROL3_DATA_FORMAT_RTP_UNSIGNED);
  if (c.has_calibration) {
    add(REG_A_CAL_COMP, 0xFF, c.cal_compensation);
    add(REG_A_CAL_BEMF, 0xFF, c.cal_back_emf);
    add(REG_FEEDBACK, 0x03, c.cal_back_emf_gain & 0x03);
  }
  add(REG_LIBRARY, 0x07, c.library & 0x07);
  return n;
}

// Sequence item: an effect id (1..123) or a pause in milliseconds.
struct SeqItem {
  bool wait;
  uint16_t value;
};

// Fills the 8 WAV_FRM_SEQ slots. Effect ids out of range are skipped (a 0
// would end the sequence); waits become WAIT slots of 10 ms units, split when
// longer than 1.27 s; anything past 8 slots is dropped. Unused slots are 0, so
// the whole array can be written to 0x04..0x0B. Returns the slots used.
// Register writes that (re)start playback of an encoded sequence (n slots).
// GO is cleared first: while a waveform plays, the chip ignores GO=1 and
// keeps running the sequence it already started, so an effect written
// mid-playback was silently lost (e.g. the knob's end-stop bump right after
// a detent tick).
struct ByteWrite {
  uint8_t reg;
  uint8_t value;
};
constexpr size_t MAX_PLAY_WRITES = SEQ_SLOTS + 2;

inline size_t build_playback(const uint8_t *seq, size_t n, ByteWrite *out) {
  if (n > SEQ_SLOTS) n = SEQ_SLOTS;
  size_t k = 0;
  out[k++] = ByteWrite{REG_GO, 0};
  for (size_t i = 0; i < n; i++) out[k++] = ByteWrite{static_cast<uint8_t>(REG_WAVESEQ1 + i), seq[i]};
  if (n < SEQ_SLOTS) out[k++] = ByteWrite{static_cast<uint8_t>(REG_WAVESEQ1 + n), 0};  // end marker
  out[k++] = ByteWrite{REG_GO, 1};
  return k;
}

inline size_t encode_sequence(const SeqItem *items, size_t count, uint8_t out[SEQ_SLOTS]) {
  for (size_t i = 0; i < SEQ_SLOTS; i++) out[i] = 0;
  size_t n = 0;
  for (size_t i = 0; i < count && n < SEQ_SLOTS; i++) {
    const SeqItem &it = items[i];
    if (!it.wait) {
      if (it.value >= 1 && it.value <= MAX_EFFECT) out[n++] = static_cast<uint8_t>(it.value);
      continue;
    }
    uint32_t units = (it.value + 5u) / 10u;  // round to nearest 10 ms
    if (units == 0 && it.value > 0) units = 1;
    while (units > 0 && n < SEQ_SLOTS) {
      uint32_t chunk = units > 127 ? 127 : units;
      out[n++] = static_cast<uint8_t>(0x80 | chunk);
      units -= chunk;
    }
  }
  return n;
}

struct CalibrationResult {
  bool ok;
  uint8_t compensation;
  uint8_t back_emf;
  uint8_t back_emf_gain;
};

inline CalibrationResult decode_calibration(uint8_t status, uint8_t comp, uint8_t bemf, uint8_t feedback) {
  return CalibrationResult{(status & STATUS_DIAG_RESULT) == 0, comp, bemf, static_cast<uint8_t>(feedback & 0x03)};
}

}  // namespace drv2605_logic

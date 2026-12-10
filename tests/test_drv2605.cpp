// Native tests for components/drv2605/drv2605_logic.h. Run: tests/run.sh
#include <cstdio>
#include <cstring>

#include "../components/drv2605/drv2605_logic.h"

static int failures = 0;
#define CHECK(cond)                                               \
  do {                                                            \
    if (!(cond)) {                                                \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                 \
    }                                                             \
  } while (0)

using namespace drv2605_logic;

// Simulated register file starting at datasheet reset values.
struct Chip {
  uint8_t r[0x23]{};
  Chip() {
    r[REG_STATUS] = 0xE0;
    r[REG_MODE] = 0x40;
    r[REG_LIBRARY] = 0x01;
    r[REG_RATED_VOLTAGE] = 0x3E;
    r[REG_OD_CLAMP] = 0x8C;
    r[REG_A_CAL_COMP] = 0x0C;
    r[REG_A_CAL_BEMF] = 0x6C;
    r[REG_FEEDBACK] = 0x36;
    r[REG_CONTROL1] = 0x93;
    r[REG_CONTROL2] = 0xF5;
    r[REG_CONTROL3] = 0xA0;
    r[REG_CONTROL4] = 0x20;
  }
  void apply(const RegUpdate *u, size_t n) {
    for (size_t i = 0; i < n; i++) r[u[i].reg] = apply_update(r[u[i].reg], u[i]);
  }
};

static void test_chip_id() {
  CHECK(device_id(0xE0) == 7);
  CHECK(std::strcmp(chip_name(0xE0), "DRV2605L") == 0);
  CHECK(std::strcmp(chip_name(0x60), "DRV2605") == 0);
  CHECK(std::strcmp(chip_name(0x80), "DRV2604") == 0);
  CHECK(std::strcmp(chip_name(0xC8), "DRV2604L") == 0);  // DIAG bit ignored
  CHECK(std::strcmp(chip_name(0x00), "unknown") == 0);
  CHECK(has_rom_library(0x60) && has_rom_library(0xE0));
  CHECK(!has_rom_library(0x80) && !has_rom_library(0xC0));
  CHECK(library_supported(7, 0xE0));
  CHECK(!library_supported(7, 0x60));
  CHECK(library_supported(6, 0x60));
}

static void test_voltages() {
  // ERM: 3.0 V avg / 21.18 mV = 141.6
  CHECK(rated_voltage_reg(Actuator::ERM, 3.0f, 0) == 142);
  // LRA 2.0 Vrms at 205 Hz: 2.0 * sqrt(1 - 1.5e-3*205) / 20.58e-3 = 80.9
  CHECK(rated_voltage_reg(Actuator::LRA, 2.0f, 205.0f) == 81);
  // LRA 1.8 Vrms at 170 Hz: sqrt(0.745) = 0.8631 -> 75.5
  uint8_t v170 = rated_voltage_reg(Actuator::LRA, 1.8f, 170.0f);
  CHECK(v170 == 75 || v170 == 76);
  CHECK(rated_voltage_reg(Actuator::ERM, 9.0f, 0) == 255);  // clamped
  CHECK(rated_voltage_reg(Actuator::LRA, 2.0f, 1000.0f) == 0);  // nonsense frequency
  CHECK(od_clamp_reg(Actuator::LRA, 3.0f) == 141);  // 3.0 / 21.22 mV
  CHECK(od_clamp_reg(Actuator::ERM, 3.0f) == 139);  // 3.0 / 21.59 mV
  CHECK(od_clamp_reg(Actuator::ERM, -1.0f) == 0);
}

static void test_drive_time() {
  CHECK(lra_drive_time(205.0f) == 19);  // matches reset 0x13
  CHECK(lra_drive_time(170.0f) == 24);  // 2.94 ms half period
  CHECK(lra_drive_time(235.0f) == 16);
  CHECK(lra_drive_time(50.0f) == 31);   // clamped
  CHECK(lra_drive_time(0.0f) == 0x13);  // unknown -> default
}

static void test_rtp() {
  CHECK(rtp_from_level(0.0f) == 0);
  CHECK(rtp_from_level(-1.0f) == 0);
  CHECK(rtp_from_level(1.0f) == 255);
  CHECK(rtp_from_level(2.0f) == 255);
  CHECK(rtp_from_level(0.5f) == 128);
}

static void test_init_lra_like_factory() {
  // What the factory firmware does: LRA, library 6, chip defaults otherwise.
  Config c;
  c.actuator = Actuator::LRA;
  c.library = 6;
  RegUpdate u[MAX_INIT_UPDATES];
  size_t n = build_init(c, u, MAX_INIT_UPDATES);
  Chip chip;
  chip.apply(u, n);
  CHECK(u[0].reg == REG_MODE && u[0].value == 0);  // standby is left first
  CHECK(chip.r[REG_MODE] == 0x00);
  CHECK(chip.r[REG_LIBRARY] == 0x06);
  CHECK(chip.r[REG_FEEDBACK] == 0xB6);  // N_ERM_LRA set, rest untouched
  CHECK(chip.r[REG_CONTROL3] == 0xA8);  // unsigned RTP
  CHECK(chip.r[REG_RATED_VOLTAGE] == 0x3E);
  CHECK(chip.r[REG_OD_CLAMP] == 0x8C);
  CHECK(chip.r[REG_CONTROL1] == 0x93);
}

static void test_init_erm_full() {
  Config c;
  c.actuator = Actuator::ERM;
  c.library = 1;
  c.rated_voltage = 3.0f;
  c.overdrive_clamp = 3.0f;
  c.lra_frequency = 170.0f;  // ignored for ERM
  c.has_calibration = true;
  c.cal_compensation = 0x0A;
  c.cal_back_emf = 0x7B;
  c.cal_back_emf_gain = 1;
  RegUpdate u[MAX_INIT_UPDATES];
  size_t n = build_init(c, u, MAX_INIT_UPDATES);
  CHECK(n <= MAX_INIT_UPDATES);
  Chip chip;
  chip.r[REG_FEEDBACK] = 0xB6;  // was LRA
  chip.apply(u, n);
  CHECK(chip.r[REG_FEEDBACK] == 0x35);  // ERM, gain 1, brake/loop untouched
  CHECK(chip.r[REG_RATED_VOLTAGE] == 142);
  CHECK(chip.r[REG_OD_CLAMP] == 139);
  CHECK(chip.r[REG_CONTROL1] == 0x93);
  CHECK(chip.r[REG_A_CAL_COMP] == 0x0A);
  CHECK(chip.r[REG_A_CAL_BEMF] == 0x7B);
  CHECK(chip.r[REG_LIBRARY] == 1);
}

static void test_init_lra_frequency_keeps_boost() {
  Config c;
  c.lra_frequency = 235.0f;
  c.rated_voltage = 2.0f;
  RegUpdate u[MAX_INIT_UPDATES];
  Chip chip;
  chip.apply(u, build_init(c, u, MAX_INIT_UPDATES));
  CHECK(chip.r[REG_CONTROL1] == (0x80 | 16));
  CHECK(chip.r[REG_RATED_VOLTAGE] == rated_voltage_reg(Actuator::LRA, 2.0f, 235.0f));
  // Truncation when the caller's buffer is short.
  CHECK(build_init(c, u, 2) == 2);
}

static void test_sequence() {
  uint8_t out[SEQ_SLOTS];
  SeqItem one[] = {{false, 7}};
  CHECK(encode_sequence(one, 1, out) == 1);
  CHECK(out[0] == 7 && out[1] == 0);

  SeqItem mixed[] = {{false, 1}, {true, 100}, {false, 0}, {false, 124}, {false, 47}, {true, 4}};
  CHECK(encode_sequence(mixed, 6, out) == 4);
  CHECK(out[0] == 1);
  CHECK(out[1] == (0x80 | 10));
  CHECK(out[2] == 47);  // 0 and 124 skipped
  CHECK(out[3] == (0x80 | 1));  // 4 ms rounds up to one 10 ms unit
  CHECK(out[4] == 0);

  SeqItem long_wait[] = {{false, 14}, {true, 3000}, {false, 14}};
  CHECK(encode_sequence(long_wait, 3, out) == 5);
  CHECK(out[1] == 0xFF && out[2] == 0xFF && out[3] == (0x80 | 46));
  CHECK(out[4] == 14);

  SeqItem many[10];
  for (int i = 0; i < 10; i++) many[i] = SeqItem{false, static_cast<uint16_t>(i + 1)};
  CHECK(encode_sequence(many, 10, out) == 8);
  CHECK(out[7] == 8);

  SeqItem zero_wait[] = {{true, 0}};
  CHECK(encode_sequence(zero_wait, 1, out) == 0);
  CHECK(encode_sequence(nullptr, 0, out) == 0);
}

static void test_calibration_decode() {
  CalibrationResult ok = decode_calibration(0xE0, 0x0B, 0x8F, 0xB6);
  CHECK(ok.ok && ok.compensation == 0x0B && ok.back_emf == 0x8F && ok.back_emf_gain == 2);
  CHECK(!decode_calibration(0xE8, 0, 0, 0).ok);
}

// Regression: an effect started while another plays must stop it first
// (GO=0) or the chip ignores the new GO and the effect is lost.
static void test_playback_restarts() {
  uint8_t seq[SEQ_SLOTS] = {14, 0, 0, 0, 0, 0, 0, 0};
  ByteWrite w[MAX_PLAY_WRITES];
  size_t k = build_playback(seq, 1, w);
  CHECK(k == 4);
  CHECK(w[0].reg == REG_GO && w[0].value == 0);
  CHECK(w[1].reg == REG_WAVESEQ1 && w[1].value == 14);
  CHECK(w[2].reg == REG_WAVESEQ1 + 1 && w[2].value == 0);
  CHECK(w[3].reg == REG_GO && w[3].value == 1);

  uint8_t full[SEQ_SLOTS] = {1, 2, 3, 4, 5, 6, 7, 8};
  k = build_playback(full, SEQ_SLOTS, w);
  CHECK(k == SEQ_SLOTS + 2);  // no end marker when all slots are used
  CHECK(w[0].reg == REG_GO && w[0].value == 0);
  CHECK(w[SEQ_SLOTS].reg == REG_WAVESEQ1 + 7 && w[SEQ_SLOTS].value == 8);
  CHECK(w[k - 1].reg == REG_GO && w[k - 1].value == 1);
}

int main() {
  test_chip_id();
  test_voltages();
  test_drive_time();
  test_rtp();
  test_init_lra_like_factory();
  test_init_erm_full();
  test_init_lra_frequency_keeps_boost();
  test_sequence();
  test_playback_restarts();
  test_calibration_decode();
  if (failures) {
    std::printf("drv2605: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("drv2605 tests pass\n");
  return 0;
}

#pragma once
// Plain C++ (no ESPHome/IDF): turns raw PCNT readings into count deltas.
// A PCNT unit counts 0..kPcntLimit-1 and wraps to 0 when it reaches
// kPcntLimit, so a reading smaller than the previous one means it wrapped.

namespace knob_pcnt_logic {

constexpr int kPcntLimit = 30000;

// Pulses since the previous reading of one counter.
class PulseDelta {
 public:
  int update(int reading) {
    int d = reading - last_;
    if (d < 0) d += kPcntLimit;
    last_ = reading;
    return d;
  }

 private:
  int last_{0};
};

// Running knob position: pulses on the "up" line minus the "down" line.
class KnobCount {
 public:
  // Returns true when the position changed.
  bool update(int up_reading, int down_reading) {
    const int d = up_.update(up_reading) - down_.update(down_reading);
    position_ += d;
    return d != 0;
  }
  int position() const { return position_; }

 private:
  PulseDelta up_, down_;
  int position_{0};
};

}  // namespace knob_pcnt_logic

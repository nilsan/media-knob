// Host test for components/knob_pcnt/knob_pcnt_logic.h
#include <cassert>
#include <cstdio>
#include "../components/knob_pcnt/knob_pcnt_logic.h"

using knob_pcnt_logic::KnobCount;
using knob_pcnt_logic::kPcntLimit;
using knob_pcnt_logic::PulseDelta;

int main() {
  // Plain counting.
  PulseDelta d;
  assert(d.update(0) == 0);
  assert(d.update(3) == 3);
  assert(d.update(3) == 0);
  // Wrap: counter reached kPcntLimit and restarted at 0.
  PulseDelta w;
  assert(w.update(kPcntLimit - 2) == kPcntLimit - 2);
  assert(w.update(1) == 3);

  // Up line adds, down line subtracts (regression: knob is two pulse
  // lines, one per direction, not quadrature).
  KnobCount k;
  assert(!k.update(0, 0));
  assert(k.update(5, 0) && k.position() == 5);
  assert(k.update(5, 2) && k.position() == 3);
  // Same number of pulses on both lines between polls: no net move.
  assert(!k.update(6, 3) && k.position() == 3);
  // Down past zero goes negative.
  assert(k.update(6, 10) && k.position() == -4);
  // Wrap on the up line.
  KnobCount kw;
  kw.update(kPcntLimit - 1, 0);
  assert(kw.update(2, 0) && kw.position() == kPcntLimit + 2);

  std::puts("knob_pcnt tests pass");
  return 0;
}

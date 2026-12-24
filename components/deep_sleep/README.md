# deep_sleep (from ESPHome)

A copy of ESPHome 2026.10.2's `deep_sleep` component with the ESP32-S31
left out of the ext0 and touch-pad wake-up code (`deep_sleep_esp32.cpp`,
marked `media-knob:`); stock ESPHome does not compile `deep_sleep` for the
S31. The knob wake-up (ext1 on the encoder pins) is set up in
`media_knob_power.h` instead, since ESPHome's `esp32_ext1_wakeup` option
does not list the S31 for `ANY_LOW` either.

Also added: `clear_sleep_duration()`, for a deep sleep without a timer
wake-up (battery empty). It clears the timer that automatic light sleep
leaves set.

Drop this copy once upstream supports the S31 and a sleep without a timer.

This folder keeps ESPHome's license, not the repository's MPL-2.0: the C++
files are GPL-3.0 and the Python files MIT, see [LICENSE](LICENSE).

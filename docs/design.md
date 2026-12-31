# Media Knob: design and internals

Setup and controls are in the [README](../README.md). This file explains
how it works inside.

`media-knob.yaml` turns the Guition JC3636F118 knob into a
now-playing display and volume knob for Spotify. The album art fills the
round screen, with title and artist on a dark scrim at the bottom. The
volume is a thin ring around the edge, open at the bottom; the playing
Spotify Connect device (e.g. "Office PC") sits in that gap. Below the artist is
a thin track-progress bar with the shuffle (left) and repeat (right)
icons, green when on. A pill at the top shows the playlist name.
A small red battery icon appears at the top edge when the battery is low.

The only data source is Home Assistant's Spotify integration, so it follows
Spotify on whatever device plays (phone, PC, speaker).

Files:

| File | What |
|---|---|
| `media-knob.yaml` | the device: inputs, scripts, LVGL layout |
| `source_ha.yaml` | HA media_player attributes, HA actions (incl. browse with response template) |
| `media_knob_logic.h` | pure logic: volume stepping and clamping, volume send/settle state machine, art URL, art pipeline (JPEG scale choice, centre crop, bilinear RGB565 resample, newest-URL-wins job queue, double-buffer handoff), UTF-8 clean-up and ellipsis, HA list parsing, screen idle levels, ring fade, battery % and low alarm, HA time parsing, progress interpolation, refresh pacing, playlist list model, redraw band planning |
| `media_knob_ui.h` | LVGL glue (only called after `ui_ready`), redraw bands |
| `media_knob_art.h` | album-art task on core 0: download, JPEG decode, resample, handoff to the loop |
| `components/media_knob_art/` | build dependencies of the art task only (esp_http_client, JPEGDEC, lv_image); `media_knob_art:` in the YAML |
| `tests/test_media_knob.cpp` | host tests for `media_knob_logic.h` (`sh tests/run.sh`) |

## Home Assistant interface

### Entities and attributes read

From `${media_entity}`: the state (`playing`, `paused`, `idle`, `off`) and
the attributes `media_title`, `media_artist`, `media_album_name`,
`entity_picture`, `volume_level`, `source` (the active Spotify Connect
device), `source_list` (devices Spotify can see), `media_playlist`,
`shuffle`, `repeat`, `media_duration`, `media_position` and
`media_position_updated_at`. A `homeassistant` time source gives the
device the wall clock for the progress bar.

Actions called: `media_player.volume_set`, `media_player.media_play_pause`,
`media_player.media_next_track`, `media_player.media_previous_track`,
`media_player.select_source`, `media_player.browse_media` (with
`capture_response`), `media_player.play_media` and
`homeassistant.update_entity`.

HA's ESPHome integration sends nothing when an attribute disappears, so the
playlist pill can keep showing an old playlist after playback moves to
something without one (e.g. a single track from search), until the next
playlist starts.

### Faster updates (`refresh_interval`)

HA's Spotify integration polls Spotify only about every 30 s, so a track
changed on the phone used to show up late. While the screen is on (not
dimmed or off) and something is playing or paused, the knob calls
`homeassistant.update_entity` on the entity every `refresh_interval` (5 s).
It also calls it once about 1 s after its own play/pause, next, previous
and playlist play, and once when the screen wakes. It never calls it per
knob step, and not at all while dimmed or off. HA debounces these refresh
requests (about 10 s between real Spotify polls in practice), so the real
rate is lower than the setting.

The device exposes nothing new to HA beyond the shared board entities.

## Controls

| Input | Action |
|---|---|
| Knob | Volume ±`volume_step` (2 %) per detent. The ring turns green and brighter, and the % appears in the middle. Both stay translucent so the album art shows through: the ring at most `ring_active_opa` (128/255, 50 %), the % bubble background `bubble_bg_opa` (45 %) and its digits `bubble_text_opa` (65 %). End-stop bump (`haptic_limit`) at 0 % and at `volume_max`. No tick per detent: the encoder clicks by itself. |
| Tap | Play/pause, after a `double_tap_window` (320 ms) wait. Confirm click. A pause symbol stays on while paused. |
| Double tap | Next track. Double click (`haptic_skip`: the confirm click twice, 80 ms apart), so skips feel different from play/pause. |
| Swipe left / right | Next / previous track. Double click. |
| Swipe up | Playlist list (see below). |
| Swipe down | Battery panel (see Battery). Closes on a tap, swipe up or knob turn (the turn changes nothing else) or after `batt_timeout` (8 s). A second swipe down goes on to the source picker, the screen above the battery panel. Swipe down also closes the playlist list. |
| Long press, or swipe down twice | Source picker: swipe up goes back to now-playing; the knob scrolls the Spotify Connect devices, a tap selects one (confirm click), and a long press or `picker_timeout` (8 s) closes the picker. The active device is shown in green. With no device list, the long press gives a limit bump. |
| Idle | The screen dims after `dim_after_s` (60 s) and turns off after `off_after_s` (300 s). The first touch or detent only wakes the screen. |

**Cover frames.** Some covers have a thin light frame baked in, sometimes
with a coloured rule inside it; the round screen shows it as four slivers
where the circle touches the square's edges. Detecting frames proved
unreliable (a real frame was found on one side and missed on another,
while white background art was taken for a frame and its title cut off).
So every cover is zoomed in evenly by 7 % (`ART_ZOOM_PCT`, 3.5 % per side),
which hides frames up to that depth (seen so far: 1–3 %) and never crops
one side more than another. The square's corners are outside the circle
anyway.

**Key-press volume (NVIDIA Shield → receiver over CEC).** Spotify's
volume for the Shield is an absolute level that the Shield
turns into a slow train of CEC steps to the receiver. When `step_source`
is playing, the knob instead sends one `media_player.volume_up/down` per
detent to `step_entity` (the Shield's Android TV Remote
entity), exactly like the Shield remote's volume keys. Steps go out one
per `step_gap_ms` (100 ms), at most `step_max_pending` (6) queued. The latest
input wins: turning back cancels what is queued the other way, and steps
not sent within `step_expire_ms` (400 ms) of the last detent are dropped, so
nudging the knob here and there never builds a backlog. The receiver reports no level
back, so the ring is hidden and a speaker icon flashes per detent.

**Devices that refuse remote volume (phones).** Spotify does not allow
volume control on some Connect devices, typically phones; HA then clears
the `volume_set` bit (4) in the entity's `supported_features` (444983 →
444979) and reports a stale `volume_level`. The knob reads that bit: the
ring is hidden, and turning gives the end-stop bump and a crossed-speaker
icon instead of sending anything. It comes back when playback moves to a
device that allows it.


### Playlist list (swipe up)

Swipe up opens the user's Spotify playlists (`media_player.browse_media`
on `current_user_playlists`). The knob scrolls (the current row is in the
middle, big; end-stop bump at both ends, no tick per row), a tap plays the
playlist (`media_player.play_media`), and swipe down or `list_timeout`
(10 s) without input returns to the now-playing view. The list shows at
most `list_max` (20) playlists, in Spotify's order. A fetched list is
reused for `list_cache_s` (300 s); after that, or after an error, opening
fetches again.

The browse call is non-blocking. HA renders a `response_template` that
trims the answer to one short line per playlist
(`<flags>|<type>|<id>|<title>`), so the knob only parses about 1–2 kB
(`parse_browse` in `media_knob_logic.h`). HA's Spotify integration does not
expose the play queue ("next up"), so playlists are the closest thing.

A swipe in LVGL also ends in a release, which would count as a tap; a flag
set by the gesture and cleared on the next press suppresses that tap or
long press. Gestures are logged at INFO (`[gesture] Swipe up` etc.).

### Battery

**Battery panel.** Swipe down from the now-playing view: the charge in big
digits, a bar (green; amber below 2 × `battery_low_pct`, i.e. 40 %; red
below 20 %), "On battery" / "Battery low" and the voltage. On USB the
sensor sees the USB rail, not the cell, so the panel says "On USB power"
and "Level shows when unplugged". It updates with each reading (every
30 s) while open. Text and colours come from `battery_view()` in
`media_knob_logic.h` (host-tested).

`battery_voltage` (common/board.yaml) reads the supply rail through a
divider and the S31's uncalibrated ADC. The factory divider constants
(×1.667) read 5.0–5.2 V on battery, which a Li-ion cell can't be, so the
scale was fitted on a discharge test instead: 5.19 V raw just after
unplugging a full cell ≈ 4.17 V, giving ×1.34, and a second point where the
board cut out (3.81 V on that scale) maps to 3.40 V. On battery it now reads
the cell voltage (≤ ~4.2 V); on USB the rail reads 4.5–4.9 V, so anything
above 4.32 V counts as USB power. No multimeter reading has confirmed the
scale yet.

The voltage maps to a charge estimate with a typical Li-ion curve
(4.20 V = 100 %, 3.74 V = 20 %), with 0 % at 3.40 V where the board cuts
out. Home Assistant gets a
**Battery** % entity (unknown while on USB) and a **USB Power** entity. The
small red icon on screen appears below `battery_low_pct` (20 %) and goes
away again at 25 % or when USB is plugged in (hysteresis, so it does not
flicker).

### Power (light idle)

The screen dims after `dim_after_s` (60 s) and goes dark after
`off_after_s` (300 s). 1.5 s after it goes dark the knob enters **light
idle**:

- LVGL is paused (`lvgl.pause`), so nothing is rendered.
- The CPU may drop from 320 MHz to `idle_mhz` (40 MHz). ESP-IDF power
  management (`CONFIG_PM_ENABLE`) runs the CPU at the low clock unless a
  `CPU_FREQ_MAX` lock is held; the knob holds one while awake and releases
  it in light idle (`media_knob_power.h`). The Wi-Fi driver takes its own
  locks while it works, so Wi-Fi and the HA connection stay up.
- HA polling (`refresh_interval`) already stops while the screen is off.

Any touch or knob turn leaves light idle at once (`wake`): the lock is
taken back, LVGL resumes and redraws, and since HA kept pushing state the
screen is already current. An OTA update leaves light idle first.

Measured with `CONFIG_PM_PROFILING`: in light idle the CPU sits at 53 MHz,
not 40, because the encoder's PCNT unit holds the APB clock at its maximum;
it runs at 320 MHz only while a task has work (about 6–9 % of the time).

The panel controller sleeps too (ST77916 command 0x10, display RAM kept);
`wake` sends sleep-out (0x11) and waits the panel's 120 ms before the
backlight comes on. The commands go straight to the QSPI device, since
mipi_spi's own `write_command_` is protected.

**Song-change peek.** When the title changes while the screen is dimmed or
dark and music plays, the screen lights fully for `peek_ms` (10 s) and then
goes off. Dimmed counts too: otherwise nothing happened for the 4 minutes
between dim and off. A
touch or turn during the peek turns it into a normal wake.

**On USB power** the screen stays fully on (`usb_screen_on: "true"`), and
plugging in lights a dark screen: within about 5 s while the screen was
dimmed, up to 30 s (the battery reading interval) when it was off. After
unplugging, the dim and off times start over. HA polling
(`refresh_interval`) then also runs all the time while something is playing
or paused. Set it to `"false"` for the same timeouts as on battery.

### Power (deep sleep and check-ins)

After `sleep_after_s` (15 min) with the screen off, nothing playing
(paused counts as not playing) and no USB power, the knob goes into deep
sleep (`go_sleep`, rule in `media_knob::should_sleep`). It wakes on:

- **The knob**: the encoder lines (GPIO6/7, LP pins) idle high through the
  board's 10 kΩ pull-ups and pulse low per detent, so ext1 `ANY_LOW` on
  both catches a turn. A normal start (boot screen, then the player). The
  touch interrupt (GPIO8) is not an LP pin, so touch cannot wake it.
- **The timer**, every `checkin_interval` (15 min): a quiet **check-in**.
  The backlight stays off and the knob goes straight to light idle. Once
  HA is connected and the player state is known, it takes a fresh battery
  reading, gives HA 3 s to receive it, and sleeps again, about 10 s in
  all. If music is playing it stays up (dark, in light idle) like a normal
  session. If HA cannot be reached it gives up after 60 s.

**Battery empty.** Two readings below 3.42 V (`BatteryGuard`) put the knob
in deep sleep with no timer: only a knob turn wakes it, so after plugging in
the charger, turn the knob. If the battery is still empty it shows the boot
screen for a moment and sleeps again. An hourly check was tried and emptied
the cell in about 5 h. Automatic light sleep leaves its own wake-up timer
set, so the `deep_sleep` copy clears it (`clear_sleep_duration()`).

**Zigbee build.** "Sleep" is standby instead (Wi-Fi off, light sleep, still on
the Zigbee network; `common/zigbee.yaml`). ESPHome's main loop then runs once
a second instead of every 16 ms, and the screen, sleep, refresh, LVGL and mDNS
timers stop, so they do not keep waking the CPU
(`media_knob_mdns_pause.h`). After
`deep_after_s` (1 h) of unbroken standby on battery the knob goes on to deep
sleep without a timer: only a knob turn wakes it, with a full boot. Home
Assistant's Wake switch and touch do nothing then, and plugging in USB charges
it but does not light it. The **Standby** report (length, light sleeps, share
asleep, battery voltage) waits in RTC memory and is published 30 s after the
next boot.

**Unused parts.** The haptic driver goes to its standby mode before standby and
deep sleep (the next effect leaves it). Before deep sleep the touch controller
goes to its own sleep mode (only the reset at boot ends it), and the display
and touch lines are held at their idle level (chip select and resets high,
clock and data low). The PSRAM's supply is switched off
(`media_knob_psram_off.h`; ESP-IDF 6.1.0 leaves it on). The board also has an SD
memory chip that nothing uses: it is identified once per power-on, which puts it
in its stand-by state, and its clock is held low (`media_knob_sd.h`). The
Standby report ends with what the touch controller, haptic driver, I2C lines and
memory chip answered just before deep sleep. Sound is not used: the DAC stays muted
and its clock lines, and the microphone's, are held low so both chips stay in
their own power-down. The DAC's supply itself cannot be switched off in
firmware (its regulator's enable is tied to its input).

`media_knob_phy_fix.h` works around an ESP-IDF 6.1.0 bug in that build: the
802.15.4 interrupt takes the PHY mutex and aborts if Wi-Fi holds it. The
**PHY Guard** entity counts how often that would have happened ("saved").

The backlight starts off at every boot (`restore_mode: ALWAYS_OFF`) and a
normal start turns it on in `on_boot`; GPIO5 is held low through deep
sleep and released early at boot. HA keeps the entities' last values
while the knob sleeps, since the firmware declares deep sleep. OTA only
works while the knob is awake: turn it first.

ESPHome 2026.10.2's `deep_sleep` does not build for the S31, so
`components/deep_sleep` is a patched copy, and its `esp32_ext1_wakeup`
option does not accept `ANY_LOW` on the S31, so the knob wake-up is set
with ESP-IDF directly (`media_knob_power.h`).

### How it last went off (Last Shutdown)

A power-switch cut, an empty battery and a brownout all look the same from
outside: the device just disappears. At boot `start_kind()`
(`media_knob_power.h`) maps `esp_reset_reason()`, and `start_cause()`
(`media_knob_logic.h`, tested) turns it into text with the last battery
voltage. That voltage is the `last_volts` global, kept in flash and saved on
every 0.02 V change, at most once a minute through ESPHome's preferences. A
power-on reset after a reading below 3.45 V is "Battery empty", otherwise
"Power switch". Brownout, crash and watchdog resets keep their own names. The
result is published to the **Last Shutdown** entity. Deep-sleep wake-ups
don't publish, so HA keeps the last real shutdown. `common/base.yaml` also
exposes the raw **Reset Reason**.

### Touch controller probe

The CST816D is set to `skip_probe: true`. The driver reads the chip ID only
30 ms after its reset pulse, and the chip sometimes isn't ready that soon. It
then gave "Unknown chip ID", and touch stayed dead until a restart, even after
one restart in some cases. Without the probe, touch works as soon as the chip
has booted.

### Resuming after Spotify dropped the session

About 10 minutes after a pause Spotify ends the session (HA state
`idle`); play/pause then does nothing because no device is active. A tap
then resumes on the device last played on (`select_source`, then
`media_play` 1.5 s later), kept in RTC memory so it survives deep sleep.
If that device is not in the source list any more, the tap opens the
device picker, and choosing a device there starts playback.

### Boot screen

Until the first player state arrives from Home Assistant, a boot screen
covers everything: a record (`boot_record.png`), "Media Knob",
"Connecting to Home Assistant" and a small spinner. After 30 s without
contact the text changes to "Can't reach Home Assistant". The top edge
shows the battery ("Battery 58 %", amber/red when getting low, or "On USB
power"); `on_boot` asks the ADC for a reading at once so it is there while
a knob woken from deep sleep reconnects.

Paused or idle players darken the art. With no player, the screen shows
"Nothing playing", or "No connection" when the state is unknown after
boot. Without art there is a placeholder
record.

### Album art pipeline

ESPHome's loop task (LVGL, touch, knob, API) runs on core 1, and a tap
(~100 ms) is lost inside any long loop gap. ESPHome's `online_image` ran the
whole art load in the loop: a 250 KB, 640×640 JPEG gave 150–290 ms gaps while
downloading and one ~2 s gap while decoding (per-pixel callback + resize),
so taps and swipes failed after boot and on every track change.

The art now never touches the loop until it is finished
(`media_knob_art.h`):

1. `media_changed` builds the URL (`art_url`); when it changed it calls
   `art_request(url)`. Newest URL wins: each request bumps a generation
   (`ArtJobs`), and the task drops a stale job between HTTP reads or before
   decoding. An empty URL (nothing playing) cancels and shows the
   placeholder at once.
2. A FreeRTOS task pinned to **core 0 at priority 1** (below Wi-Fi/lwIP)
   downloads with `esp_http_client` into a PSRAM buffer (Content-Length or
   growing; limit `ART_MAX_BYTES` 1 MB, 5 s read timeout; https uses the
   certificate bundle).
3. JPEGDEC decodes at a reduced scale (`art_jpeg_scale`: the largest of
   1/2, 1/4, 1/8 that keeps the shorter side ≥ 85 % of 360 px, so 640 → 320)
   in RGB565 little-endian (LVGL's native RGB565) into a PSRAM buffer. A
   non-square image is centre-cropped; `art_resample` scales it bilinearly
   to 360×360 into one of two PSRAM output buffers, never the one the
   lv_image shows (`ArtHandoff`). Progressive JPEGs are not supported
   (Spotify covers are baseline).
4. The 50 ms interval calls `art_poll()`: under a portMUX it takes a ready
   frame for the current request and only points the lv_image at that
   buffer's `lv_image_dsc_t` (no copy). The old art stays up until the new
   one is ready; a failed load shows the placeholder.

Measured (640×640 covers, 75–250 KB from HA's media proxy on the LAN):
download 120–280 ms and decode+scale 110–180 ms on core 0, with no loop gap
from either. Redrawing the new art is a full-screen redraw (60–80 ms in one
go); it is drawn in four bands, ~20–25 ms each, with the loop running in
between (see "Redraw bands" below).

The task is parked (`art_stop_and_wait`) on `ota.on_begin` and
`esphome.on_shutdown`, and resumed on `ota.on_error`: a core-0 task
touching PSRAM across the OTA flash write crashed the board in an earlier
project. The lv_image
is created in `on_boot` (priority -100, before `ui_ready` is set) inside the
`art_holder` obj, since there is no static image source;
`components/media_knob_art` asks LVGL's codegen for `lv_image` support.

### Redraw bands

LVGL renders a refresh in the main loop, and a full-screen redraw (new art,
the pause shade, the ring changing brightness: a style change invalidates the
whole 352 px ring) took 60–85 ms, long enough to lose a tap. `bands_install`
(`media_knob_ui.h`, called in `on_boot`) splits every refresh bigger than one
draw buffer (`buffer_size: 25%`, 90 rows) into bands of rows: one band per
refresh, the rest is invalidated again and follows on the next loop pass. A
full redraw is now four refreshes of ~20–25 ms; the screen still updates top
to bottom in about the same time. The band planning (`plan_band`,
`split_rect`) is in `media_knob_logic.h` and host-tested. See
docs/threading.md.

### Volume traffic

The ring follows the knob at once. HA gets the first change immediately,
then at most one call per `send_interval_ms` (350 ms) with the newest value.
After the knob stops, the final value is sent once more after
`settle_resend_ms` (1 s). Readback from HA is ignored while a call is in
flight and for `echo_hold_ms` (1.5 s) afterwards, so the ring does not jump
back to echoes of intermediate values. If Spotify refuses the change (no
active device, no Premium), the ring snaps back to HA's value after the
hold. Volume changes made elsewhere show up when the knob is idle.

## Things to check on the hardware

- **Knob direction**: clockwise should raise the volume. If not, set
  `knob_direction: "-1"`.
- **Art colours**: the image is RGB565 little-endian (LVGL 9's native
  format; JPEGDEC `RGB565_LITTLE_ENDIAN`). If the colours look swapped,
  use `RGB565_BIG_ENDIAN` in `art_decode`.
- **Art download**: each load logs `[media_knob.art] <bytes>, 640x640 /2 ->
  360 px: download … ms, decode+scale … ms`. A warning ("connect failed",
  "HTTP 4xx", "failed after …") means the knob cannot reach `ha_base_url`
  (hairpin NAT, TLS) or the proxy token expired. Try the LAN URL.
- **Memory**: two art buffers of 360×360×2 ≈ 253 KB each in PSRAM, plus
  the download (file size, ≤ 1 MB) and the half-scale decode (320×320×2)
  while a load runs. The JPEG decoder object (~18 KB) goes in internal
  RAM when there is room (logged at boot).
- **Source names**: HA sends `source_list` as a Python list repr.
  `parse_list` handles quotes and escapes. Check that device names with
  `'` or æøå show correctly in the picker.
- **Tap vs. double tap**: if a single tap feels slow, shorten
  `double_tap_window`. If double taps register as two play/pause taps,
  lengthen it.
- **Swipes**: swipe up opens the playlists, down closes them, left/right
  skip tracks. Check the log for `[gesture] Swipe …` lines; if a direction
  is mirrored, swap the handlers on `touch_layer`.
- **Font**: titles use Inter with `GF_Latin_Core`, which covers æøå and
  most Latin scripts. Other scripts (CJK, emoji) render as gaps.

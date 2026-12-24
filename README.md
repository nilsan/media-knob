# Media Knob

<p align="center">
  <img src="docs/images/media-knob.jpg" alt="The knob in its red metal housing, showing album art, title and artist" width="560">
</p>

A Spotify knob for Home Assistant. ESPHome firmware for a round ESP32 knob
with a touch screen. It shows the album art, title and artist of whatever
your Spotify account is playing, and turns the knob into a volume control
on whichever device is playing: computer, phone, TV box or speaker.

- Album art fills the round screen, with title and artist at the bottom and
  a thin progress bar.
- The knob sets the volume: a ring around the edge, the % in the middle,
  and a haptic bump at 0 % and the top.
- Tap = play/pause (one click). Double tap or swipe left = next, swipe
  right = previous (two clicks, so you can tell them apart by feel).
- Swipe up = your playlists (including Liked Songs): scroll with the knob,
  tap to play.
- Swipe down = battery level; swipe down again = choose the Spotify Connect
  device to play on (long press goes there directly).
- The boot screen shows the battery level too.
- The screen dims after 1 min and turns off after 5 min. With the screen off
  the knob idles at a low CPU clock to save battery; any touch or turn wakes
  it instantly. A new song lights the screen for 10 s (when dimmed or off).
- On USB power the screen stays on (`usb_screen_on`).
- The picture can be turned upside down, to move the USB socket to the other
  end (`screen_mirror: "false"`).
- After 15 min with nothing playing (on battery) it goes into deep sleep:
  turn the knob to wake it (touch can't). Every 15 min it wakes briefly,
  dark, to report the battery to Home Assistant and see if music plays.
- Spotify ends the session ~10 min after a pause. A tap then resumes on the
  device you last played on, or lets you pick one.

Everything goes through Home Assistant's Spotify integration. The knob
never talks to Spotify itself, so it needs no Spotify credentials and it
follows Spotify no matter which device you started it from.

## Hardware

**Guition JC3636F118**, the battery version in a CNC metal housing:
*"1.8-inch ESP32-S31 rotary screen capacitive touch IPS screen Equipped
with rechargeable battery"* from the GUITION Official Store on AliExpress,
colour option **JC3636F118C-I-YR1**
([listing](https://www.aliexpress.com/item/1005013410752590.html)).
The board inside calls itself "S31CNC knob core board v1"; the factory
firmware calls the device "TAIJI KNOB PRO". The vendor's schematics and
demos are linked from the listing
([JC3636F118_knob_EN.zip](https://pan.jczn1688.com/directlink/1/HMI%20display/JC3636F118_knob_EN.zip)).

<p align="center">
  <img src="docs/images/media-knob-top.jpg" alt="The knob from above: playlist pill, album art, title, artist, progress bar and the volume ring" width="360">
</p>

What the firmware uses:

| Part | Details |
|---|---|
| SoC | ESP32-S31NRV16 (dual core RISC-V, Wi-Fi 6, Bluetooth), 16 MB flash, 16 MB octal PSRAM |
| Display | 1.8" round IPS, 360×360, ST77916 over QSPI (the listing's "320x320" is wrong) |
| Touch | CST816D, capacitive (I²C) |
| Knob | rotary encoder with physical detents (no push button) |
| Haptics | DRV2605L driving an LRA motor |
| Power | Li-ion battery (800 mAh according to a buyer), TP4055 charger, on/off slide switch, USB-C |

The board also has a DAC with a 3.5 mm line-out jack (no built-in
speaker), a PDM microphone and SD storage inside the case; this firmware
doesn't use them. The full pin map, with the evidence
for each pin, is in [docs/hardware.md](docs/hardware.md).

The USB-C port only carries data to the ESP32 in one orientation: flipped,
the knob still charges, but the computer doesn't see it (tested). If it
doesn't show up, flip the plug, and make sure the cable carries data (many
USB-C cables only carry power).

## How it works

```
Spotify app (computer / phone / TV)
        │  Spotify Connect
        ▼
   Spotify cloud  ◄──── polls ────  Home Assistant (Spotify integration)
                                          │  ESPHome native API
                                          ▼
                                      the knob
```

- **Reading.** Home Assistant's Spotify integration exposes the account
  as one `media_player` entity: state, title, artist, album, cover, volume,
  device, playlist, shuffle/repeat and position. The knob subscribes to
  those attributes over the ESPHome API.
- **Faster updates.** The integration polls Spotify only every ~30 s. While
  the knob's screen is on, it asks HA to refresh the entity every 5 s
  (`homeassistant.update_entity`) and right after its own button presses,
  so a track skipped on the phone shows up within a few seconds. While the
  screen is off it asks for nothing.
- **Control.** Volume, play/pause, next/previous, device and playlist are
  ordinary HA actions (`media_player.volume_set`, `media_play_pause`, …),
  which the integration sends to Spotify's Web API. This needs
  **Spotify Premium**.
- **Album art.** HA proxies the cover (`entity_picture`). A background task
  on the ESP32's second core downloads it, decodes the JPEG, zooms in
  slightly (so thin frames baked into some covers don't show at the
  screen's edge) and scales it to 360×360. The
  screen and touch keep running at full speed meanwhile (see
  [docs/threading.md](docs/threading.md)).
- **Playlists.** Swipe up runs `media_player.browse_media`. HA trims the
  answer to one short line per playlist before sending it, and Liked Songs
  is added as the first row.

### Computer, phone and NVIDIA Shield

The knob controls whatever Spotify device is active, but volume works
differently depending on that device:

| Playing on | Knob volume |
|---|---|
| **Computer** (Spotify desktop app) or a **Connect speaker** | Normal. The ring shows the device's Spotify volume, and the knob sets it. |
| **Phone** (Android or iOS Spotify app) | Not possible. Spotify's apps on phones don't accept remote volume changes, and Spotify offers no setting for it. HA reports this, so the knob hides the ring, and turning it gives a bump and a crossed-out speaker. Use the phone's own volume buttons. Everything else (play/pause, skip, playlists) works. |
| **NVIDIA Shield** (or another Android TV) with a receiver over HDMI-CEC | Works, through a shortcut. Spotify's own volume makes the Shield send the receiver a slow series of CEC steps, which lags badly. Instead the knob presses the Shield's volume keys through HA's **Android TV Remote** integration, one key press per knob click, just like the Shield remote. Turning back, or stopping, cancels steps that haven't gone out. The receiver reports no level, so the ring is hidden and a speaker icon flashes per click. |

The Shield shortcut is optional; see `step_source` and `step_entity` below.

## Setup

### 1. Home Assistant

1. **Spotify integration.** Settings → Devices & services → Add
   integration → Spotify. HA needs a Spotify developer app first: create
   one at <https://developer.spotify.com/dashboard> and add the redirect
   URI `https://my.home-assistant.io/redirect/oauth`. If you leave that
   out, the login fails with *"redirect_uri: Not matching
   configuration"*. While the app is in
   development mode, only the Spotify users listed under its *User
   Management* can log in.
2. Note the entity id, e.g. `media_player.spotify_yourname` (Settings →
   Entities, search "spotify").
3. **Optional, for an Android TV / Shield:** add the **Android TV Remote**
   integration for it and note its `media_player` entity. Also note the
   Shield's name as it appears in Spotify's device list (the entity's
   `source` attribute while Spotify plays on it).
4. After the knob is adopted in HA (step 3 below), open its device page →
   *Configure* → turn on **Allow the device to perform Home Assistant
   actions**. Without it the knob can show what plays but can't control
   anything.

### 2. Configuration

```sh
git clone https://github.com/nilsan/media-knob.git
cd media-knob
cp secrets.example.yaml secrets.yaml           # Wi-Fi, API key, OTA password
cp media-knob.example.yaml media-knob.local.yaml # your entities and HA URL
```

Edit both. `*.local.yaml` and `secrets.yaml` are git-ignored, so your own
names and addresses stay out of the repository. In `media-knob.local.yaml`:

| Substitution | What |
|---|---|
| `media_entity` | your Spotify entity |
| `ha_base_url` | an HA URL the knob can reach, e.g. `http://192.168.1.10:8123`; album art is downloaded from here |
| `step_source` | the Shield's Spotify device name, or `""` to turn the shortcut off |
| `step_entity` | the Android TV Remote `media_player` of that Shield |

Every other setting is a substitution in `media-knob.yaml`, with a comment
(timings, volume step, screen timeouts, opacity, list size). Override any
of them in your local file.

### 3. Build and flash

Needs ESPHome 2026.10 or newer (tested with 2026.11.3; the ESP32-S31 needs
ESP-IDF 6.1, which ESPHome downloads on the first build).

```sh
esphome run media-knob.local.yaml                  # first time: over USB
esphome run media-knob.local.yaml --device <ip>    # later: over Wi-Fi
```

Then add the device in HA (it's discovered as *Media Knob*) and do step 1.4.

The first flash replaces the factory firmware. If you want to keep the
factory firmware, back it up first:
`esptool --chip esp32s31 --port /dev/ttyACM0 read-flash 0 0x1000000 factory.bin`.
Two things to know:

- After a Wi-Fi update, leave the knob alone for 60 s. If it restarts
  sooner, it rolls back to the previous firmware.
- Opening the USB serial port resets the board.

## Controls

| Input | Action |
|---|---|
| Turn | Volume in 2 % steps. Bump at 0 % and at the maximum. |
| Tap | Play / pause |
| Double tap, swipe left | Next track (double click) |
| Swipe right | Previous track (double click) |
| Swipe up | Playlists: turn to scroll, tap to play, swipe down or wait 10 s to go back |
| Swipe down | Battery: level, bar (green, amber below 40 %, red below 20 %), USB or battery power and voltage. Tap, turn, swipe up or 8 s goes back |
| Swipe down twice, or long press | Spotify device picker: turn to choose, tap to switch, swipe up to go back |
| Any touch or turn while dark | Only wakes the screen |

A small red battery icon appears at the top when the battery is below 20 %.
Home Assistant also gets **Battery** (%) and **USB Power** entities, plus two
diagnostics: **Reset Reason** and **Last Shutdown**. Last Shutdown says how
the knob last went off: the power switch, an empty battery, a brownout or a
crash, with the battery voltage just before. The knob saves that voltage to
flash on every 0.02 V change, at most once a minute.

## Repository

| Path | What |
|---|---|
| `media-knob.yaml` | the device: settings, inputs, scripts, screen layout |
| `source_ha.yaml` | the Home Assistant side: attributes read and actions called |
| `media_knob_logic.h` | pure logic, tested on the computer (volume, art crop/scale, playlist parsing, …) |
| `media_knob_power.h`, `media_knob_phy_fix.h` | power states; Zigbee radio crash workaround |
| `media_knob_ui.h`, `media_knob_art.h` | screen code and the album-art task |
| `common/` | board support: chip, Wi-Fi/API/OTA, display, touch, knob, haptics |
| `components/` | `drv2605` haptics, `knob_pcnt` encoder, `media_knob_art` build deps, and `i2s_audio` and `deep_sleep` (ESPHome's, patched for the ESP32-S31) |
| `tests/` | host tests: `sh tests/run.sh` (needs `g++`) |
| `docs/` | [design and internals](docs/design.md), [hardware](docs/hardware.md), [threading](docs/threading.md) |

## Limits

- **Spotify Premium** is needed for any control.
- **Phones** can't have their volume set remotely (Spotify's rule).
- **No "up next".** HA's Spotify integration doesn't expose the queue.
- **One Spotify account per knob.** HA can have several accounts, but the
  knob follows one entity.
- **Battery reading is uncalibrated.** The ADC on this chip has no
  calibration yet, so the battery % (and the low-battery icon) is an
  estimate.

## How it was made

The firmware, tests and documentation were written with
[Claude Code](https://claude.com/claude-code), Anthropic's AI coding
assistant, working from my ideas, testing and feedback on the real device.

## License

[MPL-2.0](LICENSE), except `components/i2s_audio/` and
`components/deep_sleep/`, modified copies of ESPHome's components, which keep
[ESPHome's license](components/i2s_audio/LICENSE)
(C++ GPL-3.0, Python MIT). ESPHome itself is GPL-3.0 for its C++ code, so
compiled firmware falls under the GPL-3.0.

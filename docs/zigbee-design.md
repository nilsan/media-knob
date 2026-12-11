# Zigbee check-ins: research and design notes

Status (branch `zigbee`): spike B works. The knob joins Zigbee2MQTT as a
sleepy end device next to Wi-Fi (common/zigbee.yaml); z2m/media-knob.mjs
names its entities; HA wakes it through the Wake switch within about a
second.

Spike A (standby, 2026-12-11): after sleep_after_s dark and quiet, the
Zigbee build turns Wi-Fi off and allows automatic light sleep
(`standby_enter` in common/zigbee.yaml, `standby_set` in
media_knob_power.h). Findings:
- The boot error "ieee802154 sleep retention attach error" only means
  tickless idle was off; with `CONFIG_FREERTOS_USE_TICKLESS_IDLE` the radio
  retention attaches.
- No light sleep happened until the 1 ms loop watchdog and the 50 ms UI
  interval were paused in standby (they woke a core every tick), and the
  encoder's PCNT units released their APB lock.
- Reading the PCNT counters during light sleep hung core 1 on the PCNT
  spinlock (interrupt watchdog); the encoder loop is now stopped in standby.
  With that, standby ran 25+ minutes without a crash.
- Zigbee Wake ends standby; Wi-Fi is back after about 12 s.
- Not yet verified: knob wake-up (ext1 on GPIO6/7), the share of time
  asleep, the current draw. Touch cannot wake it (GPIO8 is not an RTC pin).

The rest of this document is the original research.

Originally research only. Written December 2026 against
ESPHome 2026.10.2, ESP-IDF 6.1.0 and the ESPHome 2026.11 docs; ESPHome is now
2026.11.3 (see section 7, which supersedes the deep-sleep check-in plan).
Claims that come from reading code or datasheets are marked as such; claims
that need checking on the hardware are marked **unverified**.

## The idea

Today a timer check-in (see [design.md](design.md), "Power (deep sleep and
check-ins)") wakes the knob every 15 min, connects Wi-Fi and the ESPHome
native API, reports the battery, checks whether the Spotify `media_player`
plays and sleeps again. That takes about 10 s with Wi-Fi receiving most of
the time. The idea: do the check-in over Zigbee (an 802.15.4 sleepy end
device rejoins its parent, sends a report, picks up one value and sleeps,
which should take a few seconds at most with the radio mostly off), and only
turn Wi-Fi on when the knob is really used (Spotify control, cover art).

## Short answers

| Question | Answer |
|---|---|
| One HA device or two? | **Two.** ESPHome (Wi-Fi) and ZHA/Zigbee2MQTT are separate integrations, and since HA Core 2026.8 a device belongs to exactly one config entry, so they cannot be merged. You can make it feel like one device (see "How HA sees it"). |
| Can one firmware do both? | **Yes.** ESPHome's `zigbee:` component runs next to `wifi:` + `api:` in one firmware, as a Zigbee end device. |
| Does ESPHome Zigbee support the S31? | **The code says yes, the docs don't list it.** The installed 2026.10.2 validator allows `esp32s31`; the docs list C5, C6, H2 (and H4/H21). Nobody seems to have published an S31 Zigbee build yet: first thing to try. |
| Sleepy end device in ESPHome? | Only from **ESPHome 2026.11** on ESP32 (`sleepy:` and `polling_interval:`). 2026.10.2 builds an end device that keeps its receiver on when idle. |
| Wi-Fi and 802.15.4 at once? | Yes, time-shared on the one RF path by ESP-IDF's coexistence module. Wi-Fi station + Zigbee **end device** is the supported, stable combination; a Zigbee router or a Wi-Fi access point together with Zigbee is not. ESPHome turns this on by itself. |
| Worth it? | Probably, but **measure the deep-sleep floor first**. Zigbee may cut the energy per check-in roughly 5-15x, but a board that draws a few hundred µA in deep sleep would leave less to gain than it seems. |

## 1. ESPHome Zigbee support (status December 2026)

Read from the installed package
(`esphome/components/zigbee/` in the ESPHome 2026.10.2 pipx venv) and the
[Zigbee component docs](https://esphome.io/components/zigbee/):

- **Component:** `zigbee:` (code owners luar123, tomaszduda23; a port of
  luar123's external component
  [zigbee_esphome](https://github.com/luar123/zigbee_esphome)). On ESP32 it
  uses the `espressif/esp-zigbee-lib` 2.0.4 IDF component (the new `ezb_*`
  API, native radio mode). Basic ESP32 end-device support landed in 2026.5
  ([HA community announcement](https://community.home-assistant.io/t/fyi-esphome-firmware-will-very-soon-also-have-native-zigbee-component-with-initial-support-for-building-zigbee-end-devices-with-esp32-microcontrollers-too/1007704)).
- **Variants** (`__init__.py`, `only_on_variant`): ESP32-S31, H2, H21, H4,
  C5, C6, plus nRF52 under Zephyr. The docs list only C5/C6/H2 and say H2 is
  more reliable than C6 ("some C6 boards only work close to the
  coordinator"). Whether `esp-zigbee-lib` really runs on the S31 is
  **unverified**: the
  [component registry](https://components.espressif.com/components/espressif/esp-zigbee-lib)
  says "supports all targets" and names none.
- **Role:** end device by default (`CONFIG_ZB_ZED`), `router: true` for a
  router. With `wifi:` in the config, the build warns that a router "might
  miss packets while Wifi is active". **Wi-Fi AP + Zigbee is a hard error**
  (`final_validate_esp32`): our `common/base.yaml` has a fallback `ap:` and
  `captive_portal:`, which would have to go.
- **Sleepy end device:** in 2026.10.2, `sleepy:` is nRF52-only
  (`cv.OnlyWith(CONF_SLEEPY, "nrf52")`). The ESP32 end device is set up with
  `keep_alive = 3000 ms`, `ed_timeout = 64 min` and a power descriptor of
  "synchronised receiver on when idle". ESPHome **2026.11.0** adds SED on
  ESP32 ([changelog](https://esphome.io/changelog/2026.11.0.html), esphome#20487)
  with `sleepy: true` and `polling_interval` (default 3 s, range 200 ms-1 h,
  "not higher than 7 s if the device needs to be reachable"). The same release adds a
  `zigbee.report` action (#20488) and `manufacturer`/`version` options (#20519).
  So this plan needs **ESPHome ≥ 2026.11** (and the S31 `deep_sleep` patch
  in `components/deep_sleep` re-checked on it).
- **Entities → clusters** (ESP32):
  - `sensor` → Analog Input (0x000C), or a measurement cluster with
    `cluster: device_class` for temperature, humidity, pressure, flow,
    illuminance, PM2.5, CO2. **No Power Configuration cluster (0x0001)**:
    the battery goes out as a generic Analog Input with unit `%` (or V), so
    ZHA/Z2M show it as a plain sensor, not as the device's battery.
  - `binary_sensor` → Binary Input (0x000F) (or Occupancy).
  - `switch` → Binary Output (0x0010), or On/Off (0x0006) with
    `cluster: on_off`. This is the way **into** the knob: HA writes it.
  - `number` → Analog Output (0x000D), also writable from HA.
  - `time` platform: Time cluster client (reads time from the coordinator).
  - Reporting: `report: default | force`; ZHA enforces a 30 s minimum report
    interval on some sensors, `report: force` sends on every change.
- **Events in the firmware:** `on_join` (`x` = true for a new join, false for
  a rejoin), `on_start`, `zigbee.factory_reset`, and from C++
  `is_joined()`. Incoming writes are queued from the Zigbee task and handled
  in the ESPHome loop (switch/number states, `on_turn_on`, `on_value`).
- **Threading note:** the component starts its stack in an unpinned FreeRTOS
  task (`xTaskCreate(ezb_task, "Zigbee_main", ...)`, priority raised to 5).
  On this dual-core chip it may run on core 1 next to the ESPHome loop; the
  loop watchdog in `common/base.yaml` will show it if that causes gaps. If it
  does, the task may have to be pinned to core 0 (patch or external
  component).

### Alternatives considered

- **Thread instead of Zigbee** (ESPHome API over IPv6/Thread, so it would
  stay one ESPHome device): `openthread:` supports the S31 and MTD with
  `poll_period`, but declares `CONFLICTS_WITH = ["wifi"]`. Wi-Fi and Thread
  in one ESPHome firmware are not possible today, and the native API over
  Thread (TCP + Noise handshake) would not be much cheaper than over Wi-Fi.
  Ruled out.
- **Faster Wi-Fi check-ins** (no Zigbee at all): static IP, `fast_connect`
  with a fixed BSSID/channel, and a shorter "give HA 3 s" hold could
  perhaps halve the 10 s. This keeps one device and is cheap to try; see
  Phase 0.

## 2. Wi-Fi + 802.15.4 coexistence on a single radio

- The S31, like the C6/C5, has **one RF path** shared by Wi-Fi, Bluetooth
  and 802.15.4. ESP-IDF arbitrates it in **time division** by priority; 802.15.4
  normal receive has the **lowest** priority and only gets the air when
  Wi-Fi/BLE leave gaps ([ESP-IDF RF coexistence guide](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c6/api-guides/coexist.html)).
- Espressif's support table: Wi-Fi STA + Zigbee/Thread **end device** is
  stable in scan, connecting and connected states; Wi-Fi STA + **router** is
  marked unstable; SoftAP + router is not supported. For gateways Espressif
  recommends two chips with separate antennas.
- An end device works well here because it **initiates** every exchange
  (data poll → MAC ACK with frame-pending → data); it does not need to
  listen continuously like a router.
- **What ESPHome does:** with `wifi:` present it adds the `esp_coex` IDF
  component and calls `esp_coex_wifi_i154_enable()` in
  `ZigbeeComponent::setup()` (failure marks the component failed). Nothing
  to configure by hand; `CONFIG_ESP_COEX_SW_COEXIST_ENABLE` follows from
  having both radios on. The coex guide warns against non-default Wi-Fi
  connectionless power-save window/interval settings.
- **Simultaneous vs switching:** ESPHome cannot stop and restart the Zigbee
  stack at run time, but it can start Wi-Fi late: `wifi: enable_on_boot:
  false` plus the `wifi.enable` / `wifi.disable` actions (present in
  2026.10.2). The practical pattern is therefore:
  - **Check-in boot:** Zigbee only, Wi-Fi never started.
  - **Normal session:** `wifi.enable` at once; Zigbee keeps running as an
    end device in the background (supported combination). Its polls are a few
    ms each every few seconds, so the cost to Wi-Fi throughput (album art
    downloads) should be small, but this is **unverified** on the S31.
- **Deep sleep:** the Zigbee stack does not survive deep sleep; every
  timer wake is a reboot followed by a BDB "device reboot" start and a
  rejoin to the parent from the network data kept in NVS. Espressif
  recommends light sleep for "standard" sleepy devices and leaves deep sleep
  to the application ([esp-zigbee-sdk FAQ](https://docs.espressif.com/projects/esp-zigbee-sdk/en/latest/esp32c5/faq.html)).
  Rejoin after deep sleep has been reported as slow on some C6 boards
  (10-22 s of commissioning retries, improved by a better antenna/newer SDK:
  [arduino-esp32 #11328](https://github.com/espressif/arduino-esp32/discussions/11328)).
  This is the biggest single risk for the energy estimate below.
- **Parent bookkeeping:** the end-device timeout is 64 min, so with 15 min
  check-ins the parent keeps the knob in its child table. Longer intervals
  than ~60 min mean an orphan rejoin every time (slower, **unverified**).

## 3. How Home Assistant sees it

### Two devices, by design

The knob would be paired twice: the ESPHome integration (Wi-Fi, MAC
identity) and ZHA or Zigbee2MQTT (IEEE address identity). Since HA Core 2026.8
**a device is restricted to a single config entry**; devices that used to
be shared between config entries are split, and "a physical device that is
set up by two integrations is two devices, one per config entry"
([dev blog 2026-07-21](https://developers.home-assistant.io/blog/2026/07/21/device-registry-single-config-entry),
[device registry docs](https://contributors.home-assistant.io/core/integrations/device-registry/)).
The old trick of matching `connections` (e.g. the same MAC) to merge an MQTT
device into another integration's device no longer works either: matching
is scoped to one config entry.

So: **two devices in HA, no way around it** as long as both transports
talk to HA directly. A custom ZHA quirk or Z2M external converter changes how
the Zigbee side is decoded, not which device it lands on.

### Making it feel like one device

- Name the Zigbee device after the knob ("Media Knob (Zigbee)"), same area.
- Disable or hide its entities that duplicate ESPHome ones.
- **One battery sensor:** a UI template helper linked to the ESPHome device
  (template helpers created in the UI can be linked to an existing device;
  from 2026.8 they link the entity, not their config entry,
  [dev blog 2025-07-18](https://developers.home-assistant.io/blog/2025/07/18/updated-pattern-for-helpers-linking-to-devices)).
  The template picks the newer of the ESPHome battery (while awake) and the
  Zigbee battery (check-ins). Dashboards and low-battery alerts use only that.
- The automation that answers the check-in (below) lives in HA and is the
  only place that needs both devices.

### Entities on the Zigbee side (proposal)

| ESPHome entity | Zigbee cluster | Direction | Purpose |
|---|---|---|---|
| `sensor` "Battery" (%, `report: force`) | Analog Input | knob → HA | battery at each check-in |
| `sensor` "Check-in" (counter in RTC memory, `report: force`) | Analog Input | knob → HA | changes on **every** check-in, so an HA state trigger always fires (a battery value that does not change would not) |
| `switch` "Playing" (`cluster: on_off`) or `number` "Player state" | On/Off or Analog Output | HA → knob | the answer: is Spotify playing |

ZHA creates sensor/switch/number entities from these generic clusters;
Zigbee2MQTT needs ≥ 2.8.0 for single-endpoint ESPHome devices and names with
spaces (warning in the component code, and the docs). Changing clusters later
usually means removing and re-pairing the Zigbee device.

### How the knob learns "Spotify is playing"

A sleepy end device cannot be pushed to: its parent buffers a message for
the child only for the **indirect transmission timeout, 7.68 s by default**,
and hands it over on the child's next data poll
([Silicon Labs: end devices and polling](https://docs.silabs.com/zigbee/9.0.0/zigbee-concepts-network/end-devices)).
During a 15 min deep sleep anything sent is lost, and ZHA does not queue
commands for sleeping devices ([community report](https://community.home-assistant.io/t/reliable-command-delivery-to-esp32-h2-zigbee-sleepy-end-device-zha/1010464)).
So the knob has to **ask**, then poll fast for a moment:

1. Timer wake → boot without Wi-Fi → Zigbee rejoins (`on_join`, `x` = false).
2. The knob publishes Battery and increments Check-in (forced reports).
3. It switches to a short poll interval (~250 ms) and waits up to ~4 s.
4. HA automation, triggered by the Check-in entity changing:
   set the "Playing" switch/number from `media_player.spotify_example`
   (`is_state(..., 'playing')`). ZHA sends it to the parent, which hands it
   over on the next poll.
5. The knob gets the write (`on_turn_on` / `on_value`): if playing →
   `wifi.enable`, connect the API and stay up like today's check-in; if not →
   deep sleep. If nothing arrives within the timeout → sleep (or, every Nth
   time, fall back to a Wi-Fi check-in so a broken Zigbee path cannot hide
   music forever).

Things to get right:
- Write a value even if it equals the last one (the knob's local switch
  state after reboot may be stale): a `number` with a sequence/state code,
  or acting on every received write rather than on state changes, avoids
  "nothing changed, no trigger" on either side.
- Changing the poll interval at run time is not an ESPHome option
  (`polling_interval` is static). Either set it low (e.g. 250-500 ms) and rely
  on deep sleep for the saving (the knob is only awake for seconds anyway),
  or call the `ezb_*` poll API from a lambda (**unverified** which call
  that is in esp-zigbee-lib 2.x).
- Before `deep_sleep.enter`, wait until the reports are acknowledged (or a
  fixed few hundred ms) so the last report is not cut off.
- The standard way to do "check in, then the coordinator may talk" is the
  Poll Control cluster (0x0020); ESPHome does not implement it and ZHA only
  uses it to set poll rates, so the automation pattern above is the
  pragmatic version.

## 4. Power estimate

Datasheet figures for the S31
([ESP32-S31 datasheet v0.6, preliminary](https://documentation.espressif.com/esp32-s31_datasheet_en.pdf),
tables 5-5, 5-8, 5-9, 5-10):

| State | Current |
|---|---|
| Wi-Fi RX (802.11b/g/n HT20) | 110 mA |
| Wi-Fi TX peaks | 265-377 mA |
| 802.15.4 RX | 104 mA |
| 802.15.4 TX @ 1 dBm / 13 dBm | 170 / 230 mA |
| CPU dual-core idle (WAITI) @ 320 MHz, modem sleep | 25 mA |
| Deep sleep (LP timer + LP memory) | 12 µA (chip only) |

(For comparison the C6 datasheet v1.6 gives 78 mA Wi-Fi RX and 74 mA
802.15.4 RX: [ESP32-C6 datasheet](https://documentation.espressif.com/esp32-c6_datasheet_en.pdf).)

Note that the 802.15.4 receiver draws about as much as the Wi-Fi receiver;
the saving comes entirely from **time with the radio on**.

Rough per-check-in charge, chip plus a guessed board overhead, **not measured**:

| | Awake | Average | Charge | Per day (96 check-ins) |
|---|---|---|---|---|
| Wi-Fi + API today | ~10 s | ~100-130 mA (receiver on most of the time, TX bursts, CPU) | ~0.28-0.36 mAh | ~27-35 mAh |
| Wi-Fi tuned (static IP, fast connect, shorter hold) | ~4-6 s | same | ~0.11-0.22 mAh | ~11-21 mAh |
| Zigbee SED, rejoin works first time | ~2-4 s (boot ~1 s, rejoin + reports + wait) | ~30-50 mA (CPU, brief polls) | ~0.02-0.055 mAh | ~2-5 mAh |
| Zigbee, slow rejoin (10-20 s of retries) | 10-20 s | ~60-100 mA | up to ~0.5 mAh | worse than Wi-Fi |

With the ~800 mAh cell (buyer's figure, README), check-ins alone cost
roughly a month of battery today and a few months with Zigbee. **But the
deep-sleep floor decides the outcome**: the battery divider on the ADC pin
(10 k + 15 k, docs/hardware.md) alone would draw ~160 µA ≈ 3.8 mAh/day
if it is not switched off, and the LDO, PSRAM, touch controller, haptics
driver and the sleeping display add to that. With a floor of 0.5 mA
(12 mAh/day) Zigbee still roughly halves the daily total; with 2 mA
(48 mAh/day) it barely matters. Measure before building.

Also counted per boot regardless of transport: ESPHome start-up, PSRAM
and display init with the backlight off. Keeping the check-in boot lean
(skip LVGL/panel init when `woke_by_timer()`) helps both variants.

## 5. Home Assistant checks

Checked 2026-12-11: the coordinator runs **Zigbee2MQTT 2.14.4**, so the
Zigbee side of the knob would be a Z2M device (an external converter, like
the one for a custom battery button firmware). Still open:

- Is a Zigbee coordinator set up, via **ZHA** or **Zigbee2MQTT** (Settings →
  Devices & services)? Which coordinator and firmware?
- Zigbee2MQTT version ≥ 2.8.0 if Z2M is used.
- Is there a mains-powered router or the coordinator near where the knob
  lives (the C6 warning about range; the knob is in a metal housing with a
  shared antenna)?
- Zigbee channel vs the Wi-Fi channel (e.g. Wi-Fi 1 with Zigbee 25 or 15,
  Wi-Fi 6 with Zigbee 11 or 25), to keep the shared radio's two links apart
  in frequency too.
- HA ≥ 2026.8 (device split behaviour as described above).
- ZHA's "consider battery devices unavailable after" (default 6 h) is fine
  with 15 min check-ins.

## 6. Recommendation and plan

**Recommendation:** one firmware, **two HA devices**, with the Zigbee device
treated as a low-power side channel (battery + "are you playing?") and the
ESPHome device as the real UI device. Make it look like one with a linked
template battery sensor and hidden duplicate entities. Keep the Wi-Fi
check-in as a fallback and as the default until the Zigbee path is proven.
Do not start building until Phase 0 says the check-ins are a big share of
the drain.

**Phase 0: measure (no Zigbee).**
- Measure the deep-sleep floor and one check-in with a series meter in the
  battery lead (a power profiler or a shunt and scope; a USB meter does not
  see the battery).
- Try the cheap Wi-Fi diet: `manual_ip`, `fast_connect` with fixed BSSID and
  channel, a shorter report hold, a lean check-in boot. Re-measure.
- If the floor dominates, fix that first (divider, peripherals); Zigbee
  will not help.

**Phase 1: S31 Zigbee spike** (separate minimal YAML, no display, ESPHome ≥ 2026.11).
- `zigbee:` with `sleepy: true`, `power_source: BATTERY`, `polling_interval:
  500ms`; one Battery sensor, one Check-in counter, one "Playing" switch;
  `wifi:` without `ap:`.
- Does it build and join on the S31 (esp-zigbee-lib target support)?
  Pair with ZHA/Z2M, check the interview and entities.
- Deep-sleep loop: time from wake to `on_join`, rejoin success rate over a day,
  energy per cycle.
- With Wi-Fi up: album-art-sized downloads with and without Zigbee, and the
  loop watchdog (where does `Zigbee_main` run?).

**Phase 2: integrate in media-knob.**
- A substitution such as `checkin_transport: wifi | zigbee`, with the Zigbee
  parts in their own package so the Wi-Fi-only build (and the fallback AP)
  stays available.
- `wifi: enable_on_boot: false`; on a normal boot `wifi.enable` at once;
  on a timer boot the Zigbee check-in, `wifi.enable` only if playing.
- Fallback: every Nth check-in, or after a Zigbee failure, do a Wi-Fi check-in.
- HA side: the check-in automation and the template battery sensor
  (documented in the README with `media_player.spotify_example`).
- Host tests for the new decision logic (timeouts, fallback counter) in
  `media_knob_logic.h`.

**Phase 3 (optional, speculative):** stay a sleepy end device in light sleep
instead of deep sleep, so HA can tell the knob within seconds that music
started. Depends on what the board draws in light sleep with PSRAM and the
panel asleep; probably not worth it.

### Risks

- **S31 + esp-zigbee-lib is untested** in public; the ESPHome validator
  allowing it is not proof that it works.
- **Rejoin time after deep sleep** may be seconds rather than milliseconds
  (reported on C6); that would eat most of the gain.
- **Shared antenna in a metal case:** 802.15.4 link margin is unknown; the
  docs already warn that C6 boards may need to be close to the coordinator.
- **Coexistence while awake:** Zigbee receive has the lowest priority; as an
  end device this should be fine, but art downloads and API traffic during
  Zigbee polls are untested on the S31.
- **No fallback AP:** Zigbee forbids `wifi: ap:`, so a Wi-Fi misconfiguration
  is harder to recover from (USB flashing still works).
- **Two places to keep in sync:** changing Zigbee entities means re-pairing,
  and the HA automation is part of the feature.
- **ESPHome upgrade:** 2026.11 is needed for sleepy ESP32; the local
  `components/deep_sleep` patch and the S31 workarounds need re-checking.
- **Delivery timing:** HA automation latency plus the 7.68 s parent buffer
  vs the knob's wait window; too short a window means false "not playing".

## 7. Standby: a sleepy end device that never leaves the network

Added 2026-12-11, after comparing with a Telink battery button firmware.
That button never rejoins: it sleeps in "deep sleep **with SRAM
retention**" (`PM_SLEEP_MODE_DEEP_WITH_RETENTION`), so the Zigbee stack's
state survives, and a press wakes it in milliseconds to send, poll its
parent and sleep again. The ESP32 equivalent is **light sleep**: RAM and
PSRAM keep their contents, the CPU stops, a timer or a GPIO wakes it in
about a millisecond. ESP32 deep sleep is a reboot, so the "10-22 s rejoin"
worry above only applies to deep sleep (and then only when the quick
rejoin to the known parent fails); a light-sleeping end device stays in
the network like the button.

### What ESPHome 2026.11.3 gives and what it does not

Read from the installed component (`zigbee_esp32.cpp`, `zigbee/__init__.py`):
- `sleepy: true` is now allowed on ESP32 (the S31 is in the variant list),
  with `polling_interval:` 200 ms - 60 min. It only turns the **receiver**
  off between polls (`ezb_nwk_set_rx_on_when_idle(false)`).
- It does **not** put the CPU in light sleep: no tickless idle, no
  `esp_pm` light sleep, no `esp_zb_sleep_enable`. That part is ours.
- Parent-link loss: after 4 failed polls over at least 6 s it rejoins.
- Coexistence with Wi-Fi is switched on by the component.

### Modes and which radio each uses

| Mode | When | Screen | CPU | Wi-Fi | Zigbee |
|---|---|---|---|---|---|
| **Active** | touch/turn, or the 5 s song peek | on | 320 MHz | on (API, art) | joined, polling in the background |
| **Light idle** | screen off, music playing | off, panel asleep | 53 MHz | on, power save | joined |
| **Standby** (new) | nothing playing for `standby_after` (a few min) | off | light sleep between events | **off** | sleepy end device, poll every `standby_poll` (~2-5 s) |
| **Deep sleep** | standby for many hours, or battery low | off | off | off | not running (rejoins on wake) |

Rules:
- **Wi-Fi only when the screen has something to show** (the UI, cover art,
  Spotify control). Everything a dark knob needs (battery, "music started",
  "are you there") goes over Zigbee.
- Zigbee stays joined in every mode but deep sleep, so it never pays a
  rejoin in normal use.
- The 15 min timer check-in disappears: in standby the parent poll **is**
  the check-in, and the battery is reported over Zigbee (e.g. every 30 min
  or on a 1 % change).

### Transitions

- **Standby → Active (knob or touch):** GPIO wake-up from light sleep. The
  screen comes on at once with the state in RAM (last title and art are
  still there, marked stale), `wifi.enable` with a fixed IP and fixed BSSID
  and channel (`fast_connect`), API up in about 1-2 s (**to measure**).
  Inputs during that gap: **volume and play/pause can go over Zigbee at
  once** (HA automation calls the media player), so the knob feels instant;
  everything else waits for the API.
- **Standby → Active (music started elsewhere):** an HA automation on
  `media_player.spotify_example` turning `playing` sets a Zigbee attribute
  on the knob; the parent hands it over on the next poll (≤ `standby_poll`;
  it must be below the parent's 7.68 s buffer). The knob turns Wi-Fi on and
  peeks or goes to light idle. Same channel for "HA wants you awake".
- **Light idle → Standby:** nothing playing for `standby_after`: Wi-Fi off,
  CPU light sleep on.
- **Standby → Deep sleep:** optional, only if the measured standby current
  makes it worth it (e.g. overnight), or on low battery.

### What has to be built

1. **CPU light sleep in ESPHome.** `CONFIG_FREERTOS_USE_TICKLESS_IDLE`,
   `esp_pm_configure(light_sleep_enable = true)` only in standby, and the
   main loop must stay idle long enough to sleep: in standby the 1 ms
   loop watchdog interval, LVGL and the 1-2 s intervals must be parked (or
   the loop blocks in a standby function that waits on a semaphore set by
   the Zigbee and GPIO callbacks). The Zigbee stack needs
   `esp_zb_sleep_enable(true)` and to call `esp_zb_sleep_now()` on
   `ESP_ZB_COMMON_SIGNAL_CAN_SLEEP` (Espressif's sleepy end device example),
   which ESPHome does not do: a small local component or a lambda hook.
2. **GPIO wake from light sleep** on the encoder pins (GPIO6/7, low pulse)
   and the touch interrupt (GPIO8): `gpio_wakeup_enable` +
   `esp_sleep_enable_gpio_wakeup`. Unlike deep sleep, touch can wake it.
3. **Peripherals quiet in standby:** panel asleep (0x10, done), backlight
   held off (done), touch in its low-power mode, DAC/amp muted or off, and
   ideally the battery divider switched (it alone may draw ~160 µA).
4. **Zigbee entities** (ESPHome `zigbee:` exposes generic clusters): Battery
   (analog input, or the real Power Configuration cluster via a custom
   cluster), "Wake" (on/off or analog output written by HA), "Volume step"
   and "Play/pause" events from the knob (analog/binary input with forced
   reports). A Z2M **external converter** gives them proper names, like the
   button's converter.
5. **HA automations:** media player starts playing → write Wake; knob
   Zigbee volume/play-pause → call the media player while the API is down.
6. **Tests:** the mode state machine (`media_knob_logic.h`): which mode,
   when Wi-Fi is on, timeouts, fallbacks (no Zigbee parent → stay on Wi-Fi
   check-ins as today).

### Order of work

1. **Measure** (multimeter in the battery lead): light idle today, deep
   sleep, a Wi-Fi check-in. Without numbers the standby gain is a guess.
2. **Spike A - light sleep without Zigbee:** Wi-Fi off, CPU light sleep,
   wake on knob/touch, measure the floor. This decides everything: if the
   board floor in light sleep is close to deep sleep, standby replaces deep
   sleep; if it is milliamps (PSRAM, panel, amp), find what draws it first.
3. **Spike B - Zigbee on the S31:** minimal YAML, `sleepy: true`, join Z2M,
   then add light sleep and measure the average with a 2-5 s poll.
4. **Integrate** behind a substitution, Wi-Fi-only build stays the default
   until standby is proven.

### Risks specific to standby

- ESPHome assumes a running loop; components that poll (ADC, touch, API
  keepalives) must tolerate long gaps. The scheduler wakes the CPU for any
  interval that remains.
- Light sleep with PSRAM and a QSPI panel on the S31 is untested; some
  peripherals need re-init after light sleep (should not, but verify).
- Wi-Fi reconnect time decides how "instant" a wake from standby feels;
  the Zigbee fast path (volume, play/pause) hides most of it.
- The 7.68 s indirect buffer bounds `standby_poll`; a shorter poll costs
  more power. HA can also retry the write.

## Sources

- ESPHome Zigbee component: https://esphome.io/components/zigbee/
- ESPHome 2026.11.0 changelog: https://esphome.io/changelog/2026.11.0.html
- Installed code: `esphome/components/zigbee/{__init__.py,zigbee_esp32.py,zigbee_esp32.cpp,zigbee_esp32.h}`,
  `esphome/components/openthread/__init__.py`, `esphome/components/wifi/__init__.py` (ESPHome 2026.10.2)
- zigbee_esphome (origin of the ESP32 code): https://github.com/luar123/zigbee_esphome
- ESP-IDF RF coexistence: https://docs.espressif.com/projects/esp-idf/en/latest/esp32c6/api-guides/coexist.html
- esp-zigbee-sdk FAQ (sleep): https://docs.espressif.com/projects/esp-zigbee-sdk/en/latest/esp32c5/faq.html
- esp-zigbee-lib component: https://components.espressif.com/components/espressif/esp-zigbee-lib
- Slow rejoin after deep sleep (C6): https://github.com/espressif/arduino-esp32/discussions/11328
- Commands to sleepy devices in ZHA: https://community.home-assistant.io/t/reliable-command-delivery-to-esp32-h2-zigbee-sleepy-end-device-zha/1010464
- End devices, polling, 7.68 s buffer: https://docs.silabs.com/zigbee/9.0.0/zigbee-concepts-network/end-devices
- HA device registry, one config entry per device: https://developers.home-assistant.io/blog/2026/07/21/device-registry-single-config-entry
  and https://contributors.home-assistant.io/core/integrations/device-registry/
- Helpers linking to devices: https://developers.home-assistant.io/blog/2025/07/18/updated-pattern-for-helpers-linking-to-devices
- ESP32-S31 datasheet v0.6 (preliminary): https://documentation.espressif.com/esp32-s31_datasheet_en.pdf
- ESP32-C6 datasheet v1.6: https://documentation.espressif.com/esp32-c6_datasheet_en.pdf

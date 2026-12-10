# Threading: keep the main loop free

Rules for firmware on this knob (ESP32-S31, two cores). They come from
real bugs: a rotating-globe renderer in an earlier project starved touch
(80–130 ms loop gaps), album-art loading here once blocked touch for ~2.8 s
after every boot and track change, and full-screen redraws cost 60–90 ms.

## Where things run

| Core | What runs there |
|---|---|
| **1** | ESPHome's `loopTask` (priority 1): every component's `loop()`, LVGL (timers, input, refresh/flush), touch reading (CST816 interrupt → read in the loop), the knob, the HA API, scripts, intervals, `online_image`, `http_request`. |
| **0** | Wi-Fi / lwIP (high priority), otherwise mostly idle. |

A tap lasts ~100 ms. If the loop is blocked longer, press and release can
both happen inside the gap and the tap is gone. Swipes fail the same way.

## Rules

1. **Nothing slow in the loop.** Budget: a loop pass should stay well under
   ~50 ms. ESPHome warns at 50 ms per component ("took a long time"); the
   loop watchdog (below) warns at 100 ms for the whole loop.
2. **Heavy work goes to a FreeRTOS task pinned to core 0, priority 1**
   (below Wi-Fi). Examples: rendering animations, image download and
   JPEG decode (the album art), anything CPU-bound over a few ms, blocking
   network I/O. Never pin heavy work to core 1, and never above priority 1
   there: it pre-empts the loop for its whole run.
3. **Hand results to the loop by pointer, not by copying.** The task fills
   a buffer (PSRAM), sets a ready flag under a `portMUX` critical section;
   the loop only swaps an `lv_image_dsc_t` / canvas buffer pointer and
   invalidates. See `media_knob_art.h` (the handoff) and `art_poll()`.
4. **LVGL is only touched from the loop**, and never before `ui_ready`
   (set in `on_boot` priority -100).
5. **Share the bus politely.** Both cores share the PSRAM/flash bus. A task
   hammering PSRAM slows the loop too: let it pause while LVGL refreshes
   (`LV_EVENT_REFR_START/READY`) and rest between work items.
6. **Stop the task before OTA and restart.** A core-0 task reading PSRAM
   during the OTA flash write crashed the board. Use
   `ota: - id: !extend ota_esphome  on_begin:` and `esphome: on_shutdown:`
   to stop it and wait until it is idle.
7. **Measure.** After any change that adds work, watch the log for
   `loop_watch` warnings during boot, HA updates and user input.

## Loop watchdog

`common/base.yaml` has a 1 ms interval that logs
`[W][loop_watch]: main loop blocked N ms` for every gap over
`loop_watch_ms` (default 100). It costs one comparison per loop pass.
Lower the threshold temporarily (e.g. `loop_watch_ms: "60"` in a project's
substitutions) when hunting for smaller stalls.

## Big LVGL redraws: draw them in bands

LVGL renders and flushes everything invalidated in one refresh, in the
loop. On the 360×360 panel a full-screen redraw costs 60–85 ms (measured
on Media Knob, December 2026): per 90-row draw buffer ~11 ms of rendering
plus ~4 ms QSPI flush (40 MHz, polling), ×4. Anything that invalidates
(almost) the whole screen does this: new album art, a full-screen shade's
opacity, any style change on a 352 px arc (a style change invalidates the
whole widget, so the ring's brightness is a full redraw). The big costs per
full redraw were the arc (13 ms: LVGL masks every pixel of its bounding box),
a full-screen translucent overlay (15 ms), a 360×190 gradient (9 ms) and the
image (5 ms). The draw buffer is in internal RAM.

Media Knob splits such refreshes (`bands_install` in
`media_knob_ui.h`, band planning `plan_band` in
`media_knob_logic.h`, host-tested): at `LV_EVENT_RENDER_START` (after the
layout update and LVGL's joining of areas) it keeps one band of rows of about
one draw buffer, and at `LV_EVENT_REFR_READY` invalidates the rest again. The
next band follows on the next loop pass, so a full redraw is four ~20–25 ms
refreshes with the loop running in between. A cursor keeps the bands moving
down the screen even while new invalidations keep arriving at the top. The
screen still sweeps top to bottom in about the same time as before.

Many small separate areas are still expensive (each area redraws every
widget under it: ~3–4 ms per area here), so avoid invalidating lots of tiles.

## Status

| Heavy work | Where |
|---|---|
| Album art download + JPEG decode + scale | core 0 task, prio 1 (`media_knob_art.h`): download 120–280 ms + decode/scale 110–180 ms off the loop; the loop only swaps the lv_image source; parked on OTA/shutdown. Was ~2.8 s in the loop. |
| Full-screen LVGL redraws (new cover, pause shade, volume ring) | drawn in bands of one draw buffer (above): longest gap ~25 ms, was 61–90 ms |

// LVGL glue for Media Knob. Firmware only (needs lvgl.h); the logic it calls
// lives in media_knob_logic.h and is host-tested. Every entry point is only
// called after on_boot has set ui_ready.
#pragma once

#include <cstdio>
#include <cstring>
#include <string>

#include "lvgl.h"
#include "lvgl_private.h"  // lv_display_t inv_areas (redraw bands)
#include "media_knob_logic.h"

namespace media_knob {

constexpr uint32_t COL_TEXT = 0xF4F1EC;
constexpr uint32_t COL_MUTED = 0x9A968F;
constexpr uint32_t COL_ACCENT = 0x1ED760;  // Spotify green: ring while turning
constexpr uint32_t COL_RING_IDLE = 0xF4F1EC;
constexpr uint32_t COL_LOW = 0xFF5A36;     // low battery
constexpr uint32_t COL_MID = 0xF5B638;     // battery getting low (amber)
constexpr uint32_t COL_MODE_OFF = 0x6E6C75;   // shuffle/repeat off
constexpr int LIST_ROWS = 5;                   // visible rows, current in the middle
constexpr int PROGRESS_SCALE = 1000;

struct Ui {
  lv_obj_t *art{nullptr};         // lv_image (YAML art_img), hidden until loaded
  lv_obj_t *placeholder{nullptr};
  lv_obj_t *shade{nullptr};
  lv_obj_t *title{nullptr}, *artist{nullptr}, *source{nullptr}, *status{nullptr};
  lv_obj_t *vol_arc{nullptr}, *vol_bubble{nullptr}, *vol_label{nullptr};
  lv_obj_t *icon{nullptr};
  lv_obj_t *splash{nullptr}, *splash_status{nullptr}, *splash_batt{nullptr};  // boot screen
  lv_obj_t *picker{nullptr}, *pick_prev{nullptr}, *pick_cur{nullptr}, *pick_next{nullptr};
  lv_obj_t *playlist{nullptr}, *battery{nullptr}, *progress{nullptr};
  lv_obj_t *shuffle{nullptr}, *repeat{nullptr};
  lv_obj_t *list{nullptr}, *list_title{nullptr}, *list_count{nullptr};
  lv_obj_t *batt{nullptr}, *batt_pct{nullptr}, *batt_unit{nullptr}, *batt_bar{nullptr};
  lv_obj_t *batt_status{nullptr}, *batt_detail{nullptr};
  bool batt_open{false};
  lv_obj_t *list_rows[LIST_ROWS]{};
  int title_chars{28}, artist_chars{34};
  int progress_shown{-2};
  uint8_t ring_shown{0};
  int vol_shown{-2};
  bool bubble_shown{false};
  bool art_visible{false};
  bool picker_open{false};
  int picker_index{0};
};

inline Ui &ui() {
  static Ui u;
  return u;
}

inline lv_color_t hex(uint32_t c) { return lv_color_hex(c); }

// lv_label_set_text redraws even when nothing changed; skip identical text.
inline void set_text(lv_obj_t *label, const std::string &text) {
  if (label == nullptr) return;
  const char *cur = lv_label_get_text(label);
  if (cur != nullptr && text == cur) return;
  lv_label_set_text(label, text.c_str());
}

inline void set_hidden(lv_obj_t *obj, bool hidden) {
  if (obj == nullptr) return;
  if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN) == hidden) return;
  if (hidden)
    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
  else
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

// Style changes invalidate the widget; skip identical ones.
inline void set_text_color(lv_obj_t *obj, uint32_t c) {
  if (obj == nullptr) return;
  lv_color_t want = hex(c);
  if (lv_color_eq(lv_obj_get_style_text_color(obj, LV_PART_MAIN), want)) return;
  lv_obj_set_style_text_color(obj, want, LV_PART_MAIN);
}

// Hide the art before a new download: the runtime image may reallocate its
// buffer while decoding, and a hidden image is never drawn.
inline void hide_art() {
  Ui &u = ui();
  u.art_visible = false;
  set_hidden(u.art, true);
  set_hidden(u.placeholder, false);
}

inline void show_art(const void *dsc) {
  Ui &u = ui();
  if (u.art == nullptr || dsc == nullptr) return;
  lv_image_set_src(u.art, dsc);
  lv_obj_center(u.art);
  lv_obj_invalidate(u.art);
  u.art_visible = true;
  set_hidden(u.art, false);
  set_hidden(u.placeholder, true);
}

// Title, artist, active device, idle text and the shade over the art.
// Boot screen still up after `ms` since boot: say what is wrong.
// Also shows the battery level (the boot screen has no swipes, and a knob
// waking from deep sleep spends a few seconds here).
inline void splash_check(uint32_t ms, float volts, int low_pct) {
  Ui &u = ui();
  if (u.splash_status != nullptr && ms > 30000) set_text(u.splash_status, "Can't reach Home Assistant");
  if (u.splash_batt != nullptr) {
    const BatteryView v = battery_view(volts, low_pct);
    set_text(u.splash_batt, splash_battery_line(v));
    set_text_color(u.splash_batt, v.low ? COL_LOW : v.mid ? COL_MID : 0x9A968F);
  }
}

inline void render_track(const Player &p) {
  Ui &u = ui();
  bool media = has_media(p.state);
  set_text(u.title, media ? utf8_ellipsize(p.title, u.title_chars) : std::string());
  set_text(u.artist, media ? utf8_ellipsize(p.artist, u.artist_chars) : std::string());
  // Spotify Connect device, in the gap at the bottom of the volume ring
  set_text(u.source, utf8_ellipsize(p.source, 18));
  std::string pl = media ? playlist_line(p.playlist, 30) : std::string();
  set_text(u.playlist, pl);
  set_hidden(u.playlist, pl.empty());
  bool modes = media && p.modes_known;
  set_hidden(u.shuffle, !modes);
  set_hidden(u.repeat, !modes);
  if (modes && u.shuffle != nullptr && u.repeat != nullptr) {
    set_text_color(u.shuffle, p.shuffle ? COL_ACCENT : COL_MODE_OFF);
    set_text(u.repeat, p.repeat == Repeat::ONE ? LV_SYMBOL_LOOP "1" : LV_SYMBOL_LOOP);
    set_text_color(u.repeat, p.repeat != Repeat::OFF ? COL_ACCENT : COL_MODE_OFF);
  }
  // The boot screen stays until the first real player state arrives.
  if (u.splash != nullptr && p.state != PlayState::UNKNOWN) {
    lv_obj_delete(u.splash);
    u.splash = nullptr;
    u.splash_status = nullptr;
    u.splash_batt = nullptr;
  }
  const char *status = "";
  if (!media) status = p.state == PlayState::UNKNOWN ? "No connection" : "Nothing playing";
  set_text(u.status, status);
  set_hidden(u.status, media);
  if (u.shade != nullptr) {
    uint8_t opa = art_shade_opa(p.state);
    if (lv_obj_get_style_bg_opa(u.shade, LV_PART_MAIN) != opa) lv_obj_set_style_bg_opa(u.shade, opa, LV_PART_MAIN);
  }
}

// Outer ring: value, brightness (opa 0..255, accent colour while turning) and
// the % bubble in the middle.
// `hot`: the knob is (recently) turning, accent colour; `opa` is already
// scaled by the ring_active_opa setting.
inline void render_volume(int pct, uint8_t opa, bool hot, bool bubble) {
  Ui &u = ui();
  if (u.vol_arc == nullptr) return;
  if (pct != u.vol_shown) {
    u.vol_shown = pct;
    lv_arc_set_value(u.vol_arc, pct < 0 ? 0 : pct);
    char buf[12];
    std::snprintf(buf, sizeof buf, "%d", pct < 0 ? 0 : pct);
    set_text(u.vol_label, buf);
  }
  if (opa != u.ring_shown) {
    u.ring_shown = opa;
    lv_obj_set_style_arc_opa(u.vol_arc, opa, LV_PART_INDICATOR);
    // Accent while the knob is (recently) turning, soft white at rest.
    lv_obj_set_style_arc_color(u.vol_arc, hex(hot ? COL_ACCENT : COL_RING_IDLE), LV_PART_INDICATOR);
  }
  if (bubble != u.bubble_shown) {
    u.bubble_shown = bubble;
    set_hidden(u.vol_bubble, !bubble);
  }
}

// Thin track-progress bar, 0..PROGRESS_SCALE; hidden when unknown (< 0).
inline void render_progress(int value) {
  Ui &u = ui();
  if (u.progress == nullptr || value == u.progress_shown) return;
  u.progress_shown = value;
  set_hidden(u.progress, value < 0);
  if (value >= 0) lv_bar_set_value(u.progress, value, LV_ANIM_OFF);
}

inline void render_battery(bool low) { set_hidden(ui().battery, !low); }

// Big symbol in the middle (play/pause/next), hidden again by the caller.
inline void flash_icon(const char *symbol) {
  Ui &u = ui();
  if (u.icon == nullptr) return;
  set_text(u.icon, symbol);
  set_hidden(u.icon, symbol[0] == 0);
}

// ------------------------------------------------------------ source picker
inline void render_picker(const Player &p) {
  Ui &u = ui();
  int n = (int) p.sources.size();
  int i = u.picker_index;
  auto name = [&](int k) { return (k >= 0 && k < n) ? utf8_ellipsize(p.sources[k], 22) : std::string(); };
  set_text(u.pick_prev, name(i - 1));
  set_text(u.pick_cur, name(i));
  set_text(u.pick_next, name(i + 1));
  bool active = i >= 0 && i < n && p.sources[i] == p.source;
  lv_obj_set_style_text_color(u.pick_cur, hex(active ? COL_ACCENT : COL_TEXT), LV_PART_MAIN);
}

inline bool open_picker(const Player &p) {
  Ui &u = ui();
  if (p.sources.empty() || u.picker == nullptr) return false;
  int cur = find_index(p.sources, p.source);
  u.picker_index = cur < 0 ? 0 : cur;
  u.picker_open = true;
  render_picker(p);
  set_hidden(u.picker, false);
  return true;
}

inline void close_picker() {
  Ui &u = ui();
  u.picker_open = false;
  set_hidden(u.picker, true);
}

// ------------------------------------------------------------ battery panel
inline void render_batt_panel(float volts, int low_pct) {
  Ui &u = ui();
  if (u.batt == nullptr) return;
  const BatteryView v = battery_view(volts, low_pct);
  const bool level = v.pct >= 0;
  set_hidden(u.batt_pct, !level);
  set_hidden(u.batt_unit, !level);
  set_hidden(u.batt_bar, !level);
  if (level) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "%d", v.pct);
    set_text(u.batt_pct, buf);
    lv_bar_set_value(u.batt_bar, v.pct, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(u.batt_bar, lv_color_hex(v.low ? COL_LOW : v.mid ? COL_MID : COL_ACCENT), LV_PART_INDICATOR);
  }
  set_text(u.batt_status, v.status);
  set_text_color(u.batt_status, v.low ? COL_LOW : 0xF4F1EC);
  set_text(u.batt_detail, v.detail);
}

inline void show_batt_panel(bool open) {
  Ui &u = ui();
  u.batt_open = open;
  set_hidden(u.batt, !open);
}

// ------------------------------------------------------------ browse list
inline void render_list(const Browser &b) {
  Ui &u = ui();
  if (u.list == nullptr) return;
  set_text(u.list_title, utf8_ellipsize(b.header(), 26));
  set_text(u.list_count, b.counter());
  const int mid = LIST_ROWS / 2;
  for (int r = 0; r < LIST_ROWS; r++) {
    int k = b.index - mid + r;
    set_text(u.list_rows[r], b.row_text(k, r == mid ? 22 : 26));
  }
}

inline void show_list(bool open) {
  Ui &u = ui();
  set_hidden(u.list, !open);
}

// ------------------------------------------------------------ redraw bands
// LVGL draws everything invalidated in one refresh, in the main loop; a
// full-screen redraw took 60-85 ms. At LV_EVENT_RENDER_START this keeps only
// one band of about one draw buffer (plan_band in media_knob_logic.h) and
// invalidates the rest again at LV_EVENT_REFR_READY, so the next band follows
// on the next loop pass (~16 ms later) and the loop runs in between.
struct Bands {
  Rect deferred[LV_INV_BUF_SIZE];
  int n{0};
  int32_t cursor{0};
  int64_t max_px{0};
};

inline Bands &bands() {
  static Bands b;
  return b;
}

inline void bands_defer(Bands &b, const Rect &r) {
  if (b.n < LV_INV_BUF_SIZE) {
    b.deferred[b.n++] = r;
    return;
  }
  Rect &u = b.deferred[LV_INV_BUF_SIZE - 1];  // full: grow the last one
  if (r.x1 < u.x1) u.x1 = r.x1;
  if (r.y1 < u.y1) u.y1 = r.y1;
  if (r.x2 > u.x2) u.x2 = r.x2;
  if (r.y2 > u.y2) u.y2 = r.y2;
}

inline void bands_render_start(lv_event_t *e) {
  auto *d = static_cast<lv_display_t *>(lv_event_get_user_data(e));
  Bands &b = bands();
  // After the layout update (which can invalidate more) and LVGL's joining of
  // overlapping areas: only the areas not joined into another count.
  Rect r[LV_INV_BUF_SIZE];
  int n = 0;
  for (uint32_t i = 0; i < d->inv_p; i++) {
    if (d->inv_area_joined[i]) continue;
    const lv_area_t &a = d->inv_areas[i];
    r[n++] = {a.x1, a.y1, a.x2, a.y2};
  }
  const Band band = plan_band(r, n, b.cursor, b.max_px);
  if (!band.split) return;
  uint32_t k = 0;
  for (int i = 0; i < n; i++) {
    Rect keep, def[2];
    int nd;
    if (split_rect(r[i], band, &keep, def, &nd)) {
      d->inv_areas[k] = {keep.x1, keep.y1, keep.x2, keep.y2};
      d->inv_area_joined[k] = 0;
      k++;
    }
    for (int j = 0; j < nd; j++) bands_defer(b, def[j]);
  }
  for (uint32_t i = k; i < d->inv_p; i++) d->inv_area_joined[i] = 0;
  d->inv_p = k;
  b.cursor = band.y2 + 1 >= lv_display_get_vertical_resolution(d) ? 0 : band.y2 + 1;
}

inline void bands_refr_ready(lv_event_t *e) {
  auto *d = static_cast<lv_display_t *>(lv_event_get_user_data(e));
  Bands &b = bands();
  if (b.n == 0) return;
  Rect r[LV_INV_BUF_SIZE];
  const int n = b.n;
  std::memcpy(r, b.deferred, sizeof(Rect) * n);
  b.n = 0;
  for (int i = 0; i < n; i++) {
    lv_area_t a = {r[i].x1, r[i].y1, r[i].x2, r[i].y2};
    lv_inv_area(d, &a);
  }
}

// From on_boot. A band is at most one draw buffer (buffer_size), i.e. one
// render + flush pass.
inline void bands_install(lv_display_t *d) {
  lv_draw_buf_t *buf = lv_display_get_buf_active(d);
  bands().max_px = buf != nullptr ? buf->data_size / 2 : 32400;  // RGB565
  lv_display_add_event_cb(d, bands_render_start, LV_EVENT_RENDER_START, d);
  lv_display_add_event_cb(d, bands_refr_ready, LV_EVENT_REFR_READY, d);
}

}  // namespace media_knob

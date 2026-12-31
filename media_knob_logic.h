// Pure logic for Media Knob (no ESPHome / LVGL dependency).
// Host-tested by tests/test_media_knob.cpp; run tests/run.sh.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace media_knob {

// ---------------------------------------------------------------- volume
struct VolStep {
  int pct;     // new volume, 0..max_pct
  bool limit;  // end stop: reached 0/max with this step, or pushed past it
};

// One knob event of `detents` clicks (sign = direction) at `step` % each.
// Unknown volume (cur < 0) does not move.
inline VolStep step_volume(int cur, int detents, int step, int max_pct = 100) {
  if (cur < 0 || detents == 0 || step <= 0) return {cur, false};
  if (cur > max_pct) cur = max_pct;
  int next = cur + detents * step;
  if (next <= 0) return {0, true};
  if (next >= max_pct) return {max_pct, true};
  return {next, false};
}

// HA volume_level (0..1) to whole percent; -1 when unknown.
inline int level_to_pct(float level) {
  if (std::isnan(level) || level < 0.0f) return -1;
  if (level > 1.0f) level = 1.0f;
  return (int) std::lround(level * 100.0f);
}

// Percent to the string HA's volume_set takes ("0.42").
inline std::string pct_to_level(int pct) {
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  char buf[8];
  std::snprintf(buf, sizeof buf, "%d.%02d", pct / 100, pct % 100);
  return buf;
}

// Sparse volume calls with a settle resend:
//   - the first change goes out at once,
//   - further changes at most every `interval_ms` (the newest value wins),
//   - the final value is sent once more `settle_ms` after the last call,
//   - readback from HA is ignored while anything is in flight and for
//     `hold_ms` after the last local change or send, so the ring does not
//     jump back to echoes of our own intermediate values.
// Time is millis(); unsigned subtraction handles wrap-around.
class VolumeSender {
 public:
  VolumeSender(uint32_t interval_ms = 350, uint32_t settle_ms = 1000, uint32_t hold_ms = 1500)
      : interval_(interval_ms), settle_(settle_ms), hold_(hold_ms) {}

  void configure(uint32_t interval_ms, uint32_t settle_ms, uint32_t hold_ms) {
    interval_ = interval_ms;
    settle_ = settle_ms;
    hold_ = hold_ms;
  }

  // The user wants `pct` now.
  void set(int pct, uint32_t now) {
    target_ = pct;
    dirty_ = true;
    settle_pending_ = false;
    last_local_ = now;
    touched_ = true;
  }

  // Call often (every ~50 ms). Returns the percent to send now, or -1.
  int poll(uint32_t now) {
    if (dirty_ && (!sent_any_ || now - last_send_ >= interval_)) {
      dirty_ = false;
      sent_ = target_;
      last_send_ = now;
      sent_any_ = true;
      settle_pending_ = true;
      return sent_;
    }
    if (!dirty_ && settle_pending_ && now - last_send_ >= settle_) {
      settle_pending_ = false;
      last_send_ = now;
      return sent_;
    }
    return -1;
  }

  // True while HA readback must not overwrite the local value.
  bool busy(uint32_t now) const {
    if (dirty_ || settle_pending_) return true;
    if (!touched_) return false;
    return now - last_local_ < hold_ || now - last_send_ < hold_;
  }

  // Drop anything in flight (e.g. the player changed).
  void cancel() {
    dirty_ = false;
    settle_pending_ = false;
  }

  int target() const { return target_; }

 private:
  uint32_t interval_, settle_, hold_;
  int target_{-1};
  int sent_{-1};
  bool dirty_{false};
  bool settle_pending_{false};
  bool sent_any_{false};
  bool touched_{false};
  uint32_t last_send_{0};
  uint32_t last_local_{0};
};

// ---------------------------------------------------------------- player
enum class PlayState { UNKNOWN = 0, OFF, IDLE, PAUSED, PLAYING, BUFFERING };

inline char lower_ascii(char c) { return (c >= 'A' && c <= 'Z') ? (char) (c - 'A' + 'a') : c; }

inline bool iequals(const std::string &a, const char *b) {
  size_t n = std::strlen(b);
  if (a.size() != n) return false;
  for (size_t i = 0; i < n; i++)
    if (lower_ascii(a[i]) != lower_ascii(b[i])) return false;
  return true;
}

// HA media_player states and playerctl statuses (Playing/Paused/Stopped).
inline PlayState parse_state(const std::string &s) {
  if (iequals(s, "playing")) return PlayState::PLAYING;
  if (iequals(s, "paused")) return PlayState::PAUSED;
  if (iequals(s, "buffering")) return PlayState::BUFFERING;
  if (iequals(s, "idle") || iequals(s, "stopped") || iequals(s, "on") || iequals(s, "standby"))
    return PlayState::IDLE;
  if (iequals(s, "off")) return PlayState::OFF;
  return PlayState::UNKNOWN;  // "unavailable", "unknown", "", ...
}

// Something is loaded (title/art are meaningful).
inline bool has_media(PlayState s) {
  return s == PlayState::PLAYING || s == PlayState::PAUSED || s == PlayState::BUFFERING;
}

// Opacity (0..255) of the black shade over the album art.
inline uint8_t art_shade_opa(PlayState s) {
  switch (s) {
    case PlayState::PLAYING:
    case PlayState::BUFFERING:
      return 0;
    case PlayState::PAUSED:
      return 130;
    default:
      return 190;
  }
}

// HA sends missing/None attributes as these strings; treat them as empty.
inline bool is_null_text(const std::string &s) {
  return s.empty() || iequals(s, "none") || iequals(s, "null") || iequals(s, "unknown") ||
         iequals(s, "unavailable");
}

// ---------------------------------------------------------------- art URL
// entity_picture is a relative "/api/media_player_proxy/<entity>?token=…&cache=…"
// path (it changes with the track). Absolute URLs pass through. Empty when
// there is no picture.
inline std::string art_url(const std::string &base, const std::string &picture) {
  if (is_null_text(picture)) return "";
  if (picture.rfind("http://", 0) == 0 || picture.rfind("https://", 0) == 0) return picture;
  std::string b = base;
  while (!b.empty() && b.back() == '/') b.pop_back();
  if (b.empty()) return "";
  if (picture[0] != '/') b += '/';
  return b + picture;
}

// ---------------------------------------------------------------- art pipeline
// The album art is fetched and decoded by a task on core 0 (media_knob_art.h);
// the main loop only swaps a finished buffer into the lv_image. The pieces
// below are plain logic, shared by both sides; the firmware serialises
// access to ArtJobs / ArtHandoff with a portMUX (no allocation inside).

constexpr int ART_SIZE = 360;                    // shown art, square, px
constexpr size_t ART_MAX_BYTES = 1024 * 1024;    // download limit
constexpr int ART_MAX_DECODED_SIDE = 1024;       // after JPEG scaling, px
constexpr size_t ART_URL_MAX = 512;              // incl. the terminating 0

// JPEG scale divisor (1, 2, 4 or 8) for a w x h image shown at `target`:
// the largest one that still leaves the shorter side >= ~85 % of target
// (the rest is a mild bilinear upscale). 640x640 -> 2 (320 px), 300 -> 1.
inline int art_jpeg_scale(int w, int h, int target) {
  if (w <= 0 || h <= 0 || target <= 0) return 1;
  const int side = w < h ? w : h;
  int s = 1;
  while (s < 8 && side / (s * 2) * 100 >= target * 85) s *= 2;
  return s;
}

// Decoded size of one dimension at scale divisor s (JPEGDEC rounds up).
inline int art_scaled_dim(int d, int s) { return s <= 1 ? d : (d + s - 1) / s; }

// Centre square of a w x h image (album art is square; others are cropped).
struct ArtCrop {
  int x0{0}, y0{0}, side{0};
};
inline ArtCrop art_center_crop(int w, int h) {
  ArtCrop c;
  c.side = w < h ? w : h;
  if (c.side < 0) c.side = 0;
  c.x0 = (w - c.side) / 2;
  c.y0 = (h - c.side) / 2;
  return c;
}

// Bilinear resampling taps for one axis: output pixel d (0..out-1) blends
// source pixels i0 and i1 with weight w (0..32) on i1. Pixel centres are
// aligned; the edges clamp.
struct ArtTap {
  int16_t i0, i1;
  uint8_t w;
};
inline void art_taps(int in, int out, ArtTap *taps) {
  for (int d = 0; d < out; d++) {
    // Source position of the output pixel centre, in 1/256 px.
    int64_t pos = ((int64_t) (2 * d + 1) * in * 256) / (2 * out) - 128;
    if (pos < 0) pos = 0;
    const int64_t max = (int64_t) (in - 1) * 256;
    if (pos > max) pos = max;
    int i = (int) (pos >> 8);
    int f = (int) (pos & 255);
    ArtTap t;
    t.i0 = (int16_t) i;
    t.i1 = (int16_t) (i + 1 < in ? i + 1 : i);
    t.w = (uint8_t) ((f + 4) >> 3);  // 0..32
    if (t.w == 32) {
      t.i0 = t.i1;
      t.w = 0;
    }
    taps[d] = t;
  }
}

// RGB565 blend with weight w (0..32) on b. The channels are spread out
// so one multiply does all three without overflow.
inline uint32_t rgb565_spread(uint16_t c) { return (c | ((uint32_t) c << 16)) & 0x07E0F81Fu; }
inline uint16_t rgb565_pack(uint32_t x) {
  x &= 0x07E0F81Fu;
  return (uint16_t) (x | (x >> 16));
}
inline uint32_t spread_lerp(uint32_t a, uint32_t b, int w) {
  return ((a * (uint32_t) (32 - w) + b * (uint32_t) w) >> 5) & 0x07E0F81Fu;
}
inline uint16_t rgb565_lerp(uint16_t a, uint16_t b, int w) {
  return rgb565_pack(spread_lerp(rgb565_spread(a), rgb565_spread(b), w));
}

// ---- edge zoom
// Some covers have a thin light frame baked in (sometimes with a coloured
// rule inside), which the round screen shows as four slivers where the
// circle touches the square's edges. Detecting frames proved unreliable:
// a real frame was found on one side and missed on another, and white
// background art was taken for a frame, cutting off its title. So every
// cover is zoomed in evenly by ART_ZOOM_PCT (3.5 % per side), which hides
// frames up to that depth (seen: 1-3 %) and never crops one side more than
// another. The corners are outside the circle anyway.
constexpr int ART_ZOOM_PCT = 7;

inline ArtCrop art_zoom_crop(int w, int h, int zoom_pct = ART_ZOOM_PCT) {
  ArtCrop c = art_center_crop(w, h);
  const int shave = c.side * zoom_pct / 200;
  if (c.side - 2 * shave >= 8) {
    c.x0 += shave;
    c.y0 += shave;
    c.side -= 2 * shave;
  }
  return c;
}

// Bilinear resample of the `crop` square of `src` (row pitch `stride`
// pixels) into the out x out `dst`. `taps` needs room for `out` entries.
// Pixels are native uint16 RGB565 (byte order is the caller's business).
inline void art_resample(const uint16_t *src, int stride, const ArtCrop &crop, uint16_t *dst, int out,
                         ArtTap *taps) {
  art_taps(crop.side, out, taps);
  for (int y = 0; y < out; y++) {
    const ArtTap ty = taps[y];
    const uint16_t *r0 = src + (size_t) (crop.y0 + ty.i0) * stride + crop.x0;
    const uint16_t *r1 = src + (size_t) (crop.y0 + ty.i1) * stride + crop.x0;
    uint16_t *o = dst + (size_t) y * out;
    for (int x = 0; x < out; x++) {
      const ArtTap tx = taps[x];
      uint32_t top = spread_lerp(rgb565_spread(r0[tx.i0]), rgb565_spread(r0[tx.i1]), tx.w);
      uint32_t bot = spread_lerp(rgb565_spread(r1[tx.i0]), rgb565_spread(r1[tx.i1]), tx.w);
      o[x] = rgb565_pack(spread_lerp(top, bot, ty.w));
    }
  }
}

// Requests from the main loop to the art task. Newest URL wins: every
// request bumps `gen`; the task drops a job as soon as it is stale. An
// empty URL cancels (nothing to show). Fixed buffers: no allocation, so
// the firmware may use it inside a critical section.
struct ArtJobs {
  char url[ART_URL_MAX]{};
  uint32_t gen{0};    // newest request
  uint32_t taken{0};  // newest request handed to the task

  // Main loop. Returns false (and cancels) when the URL is too long.
  bool request(const char *u) {
    gen++;
    size_t n = std::strlen(u);
    if (n >= ART_URL_MAX) {
      url[0] = 0;
      return false;
    }
    std::memcpy(url, u, n + 1);
    return true;
  }
  // Task: the newest job not yet taken, if any (an empty URL is taken and
  // skipped: nothing to fetch).
  bool take(char *out, uint32_t *out_gen) {
    if (taken == gen) return false;
    taken = gen;
    if (url[0] == 0) return false;
    std::memcpy(out, url, std::strlen(url) + 1);
    *out_gen = gen;
    return true;
  }
  bool stale(uint32_t g) const { return g != gen; }
};

// Finished frames from the task to the main loop: NBUF output buffers. The
// task writes only a buffer the lv_image is not using; the loop shows a
// ready one by pointing the lv_image at it (no copy).
struct ArtHandoff {
  static constexpr int NBUF = 2;
  int shown{-1};  // buffer the lv_image points at (also while hidden)
  int ready{-1};  // finished, not yet shown
  uint32_t ready_gen{0};
  uint32_t failed_gen{0};  // newest job that failed (0 none)

  // Task: a buffer to decode into; a finished-but-unshown frame in it is
  // dropped (it is older than the job now starting).
  int begin_write() {
    int w = shown == 0 ? 1 : 0;
    if (ready == w) ready = -1;
    return w;
  }
  void publish(int buf, uint32_t gen) {
    ready = buf;
    ready_gen = gen;
  }
  void fail(uint32_t gen) { failed_gen = gen; }

  enum Result { NONE, SHOW, FAILED };
  // Main loop, with the newest request generation `want`: SHOW (*buf set)
  // when the frame for it is ready, FAILED when its job failed. Frames and
  // failures for older requests are dropped.
  Result take(uint32_t want, int *buf) {
    Result r = NONE;
    if (ready >= 0) {
      if (ready_gen == want) {
        shown = ready;
        *buf = ready;
        r = SHOW;
      }
      ready = -1;
    }
    if (r == NONE && failed_gen != 0) {
      if (failed_gen == want) r = FAILED;
      failed_gen = 0;
    }
    return r;
  }
};

// ---------------------------------------------------------------- UTF-8 text
// Length of the UTF-8 sequence starting with lead byte `c`; 0 if `c` cannot
// start one (continuation byte or invalid lead).
inline int utf8_seq_len(unsigned char c) {
  if (c < 0x80) return 1;
  if (c >= 0xC2 && c <= 0xDF) return 2;
  if (c >= 0xE0 && c <= 0xEF) return 3;
  if (c >= 0xF0 && c <= 0xF4) return 4;
  return 0;
}

// Next code point boundary after position i. Invalid bytes count as one
// character each.
inline size_t utf8_next(const std::string &s, size_t i) {
  int n = utf8_seq_len((unsigned char) s[i]);
  if (n == 0 || i + n > s.size()) return i + 1;
  for (int k = 1; k < n; k++)
    if (((unsigned char) s[i + k] & 0xC0) != 0x80) return i + 1;
  return i + n;
}

inline size_t utf8_length(const std::string &s) {
  size_t n = 0;
  for (size_t i = 0; i < s.size(); i = utf8_next(s, i)) n++;
  return n;
}

// Display-safe text: invalid bytes become '?', control characters
// (newline, tab, …) become a space, runs of spaces collapse, ends trimmed.
inline std::string utf8_clean(const std::string &s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    size_t j = utf8_next(s, i);
    unsigned char c = (unsigned char) s[i];
    int want = utf8_seq_len(c);
    bool valid = want != 0 && j - i == (size_t) want;
    if (!valid) {
      out += '?';
    } else if (c < 0x20 || c == 0x7F || c == ' ') {
      if (!out.empty() && out.back() != ' ') out += ' ';
    } else {
      out.append(s, i, j - i);
    }
    i = j;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

// At most `max_chars` code points; longer text is cut at a code point boundary
// (trailing spaces dropped) and ends in "…" (U+2026, counted as one).
inline std::string utf8_ellipsize(const std::string &text, size_t max_chars) {
  std::string s = utf8_clean(text);
  if (max_chars == 0) return "";
  if (utf8_length(s) <= max_chars) return s;
  size_t keep = max_chars - 1, i = 0, n = 0;
  while (i < s.size() && n < keep) {
    i = utf8_next(s, i);
    n++;
  }
  std::string out = s.substr(0, i);
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out + "\xE2\x80\xA6";
}

// ---------------------------------------------------------------- lists
inline void append_utf8(std::string &out, uint32_t cp) {
  if (cp < 0x80) {
    out += (char) cp;
  } else if (cp < 0x800) {
    out += (char) (0xC0 | (cp >> 6));
    out += (char) (0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += (char) (0xE0 | (cp >> 12));
    out += (char) (0x80 | ((cp >> 6) & 0x3F));
    out += (char) (0x80 | (cp & 0x3F));
  } else if (cp < 0x110000) {
    out += (char) (0xF0 | (cp >> 18));
    out += (char) (0x80 | ((cp >> 12) & 0x3F));
    out += (char) (0x80 | ((cp >> 6) & 0x3F));
    out += (char) (0x80 | (cp & 0x3F));
  }
}

inline int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  c = lower_ascii(c);
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

// A list attribute as HA's ESPHome integration sends it: Python repr
// "['Kitchen', \"Anna's PC\"]" or JSON '["Kitchen","Office"]'. Handles \\ \' \"
// \n \t \xNN \uNNNN escapes. Non-ASCII text (æøå) passes through as UTF-8.
// Returns an empty list for anything that is not a bracketed list.
inline std::vector<std::string> parse_list(const std::string &s) {
  std::vector<std::string> out;
  size_t i = s.find('[');
  if (i == std::string::npos) return out;
  i++;
  while (i < s.size()) {
    char c = s[i];
    if (c == ']') return out;
    if (c == ' ' || c == ',') {
      i++;
      continue;
    }
    if (c != '\'' && c != '"') return {};  // not a list of strings
    char q = c;
    std::string item;
    i++;
    bool closed = false;
    while (i < s.size()) {
      char d = s[i++];
      if (d == q) {
        closed = true;
        break;
      }
      if (d != '\\' || i >= s.size()) {
        item += d;
        continue;
      }
      char e = s[i++];
      int digits = e == 'x' ? 2 : (e == 'u' ? 4 : 0);
      if (digits) {
        uint32_t cp = 0;
        bool ok = i + digits <= s.size();
        for (int k = 0; ok && k < digits; k++) {
          int v = hex_val(s[i + k]);
          if (v < 0) ok = false;
          cp = cp * 16 + (uint32_t) (v < 0 ? 0 : v);
        }
        if (!ok) return {};
        i += digits;
        append_utf8(item, cp);
      } else if (e == 'n') {
        item += '\n';
      } else if (e == 't') {
        item += '\t';
      } else {
        item += e;  // \\ \' \" and anything else literally
      }
    }
    if (!closed) return {};
    out.push_back(item);
  }
  return {};  // no closing bracket
}

inline int find_index(const std::vector<std::string> &list, const std::string &name) {
  for (size_t i = 0; i < list.size(); i++)
    if (list[i] == name) return (int) i;
  return -1;
}

// Picker scrolling without wrap: *limit when pushing past either end.
inline int step_index(int i, int delta, int count, bool *limit) {
  *limit = false;
  if (count <= 0) {
    *limit = true;
    return 0;
  }
  int next = i + delta;
  if (next < 0) {
    *limit = true;
    return 0;
  }
  if (next >= count) {
    *limit = true;
    return count - 1;
  }
  return next;
}

// ---------------------------------------------------------------- screen
enum class Screen { ON = 0, DIM = 1, OFF = 2 };

// `keep_on`: on USB power with usb_screen_on, the screen never dims.
inline Screen screen_level(uint32_t idle_ms, uint32_t dim_after_ms, uint32_t off_after_ms, bool keep_on = false) {
  if (keep_on) return Screen::ON;
  if (idle_ms >= off_after_ms) return Screen::OFF;
  if (idle_ms >= dim_after_ms) return Screen::DIM;
  return Screen::ON;
}

// ---------------------------------------------------------------- tap
// What a single tap does. Spotify drops the session about 10 min after a
// pause (HA state idle) and play/pause then does nothing: resume on the
// device last played on if it is still listed, else let the user pick.
enum class TapAction { TOGGLE, RESUME_ON, PICK };

inline bool session_gone(PlayState s) { return s == PlayState::IDLE || s == PlayState::OFF; }

inline TapAction tap_action(PlayState s, const std::vector<std::string> &sources, const std::string &last) {
  if (!session_gone(s)) return TapAction::TOGGLE;
  if (!last.empty() && find_index(sources, last) >= 0) return TapAction::RESUME_ON;
  if (!sources.empty()) return TapAction::PICK;
  return TapAction::TOGGLE;
}

// ---------------------------------------------------------------- deep sleep
// Whether to go to deep sleep now (docs/design.md "Power"). Never on USB,
// while music plays or with the screen on. After a timer wake-up (check-in)
// sleep once HA has the fresh battery reading (`reported`, then
// `hold_ms` for it to arrive), or after `timeout_ms` if HA can't be
// reached. Otherwise sleep after `sleep_after_ms` without input or music.
struct SleepIn {
  bool checkin{false};
  bool screen_off{false};
  bool usb{false};
  bool playing{false};
  bool reported{false};
  uint32_t since_boot_ms{0};
  uint32_t since_report_ms{0};
  uint32_t idle_ms{0};
};

inline bool is_playing(PlayState s) { return s == PlayState::PLAYING || s == PlayState::BUFFERING; }

// The player state only counts while HA is connected, or for `grace_ms` after:
// HA or Wi-Fi gone while music plays must not keep the knob up for ever.
inline bool playing_now(PlayState s, bool connected, uint32_t since_connected_ms, uint32_t grace_ms) {
  return is_playing(s) && (connected || since_connected_ms < grace_ms);
}

inline bool should_sleep(const SleepIn &s, uint32_t sleep_after_ms, uint32_t hold_ms, uint32_t timeout_ms) {
  if (s.usb || s.playing || !s.screen_off) return false;
  if (s.checkin) {
    if (s.reported && s.since_report_ms >= hold_ms) return true;
    return s.since_boot_ms >= timeout_ms;
  }
  return s.idle_ms >= sleep_after_ms;
}

// Long standby on battery: time for deep sleep? after_s 0 = never.
inline bool standby_to_deep(uint32_t standby_ms, uint32_t after_s, bool usb) {
  return after_s > 0 && !usb && standby_ms / 1000 >= after_s;
}

// Volume ring brightness after the last knob turn: full for `hold_ms`, then
// a linear fade over `fade_ms` down to `idle_opa`. 0..255.
inline uint8_t ring_opa(uint32_t since_turn_ms, uint32_t hold_ms, uint32_t fade_ms, uint8_t idle_opa) {
  if (since_turn_ms <= hold_ms) return 255;
  uint32_t t = since_turn_ms - hold_ms;
  if (fade_ms == 0 || t >= fade_ms) return idle_opa;
  return (uint8_t) (255 - (int) (255 - idle_opa) * (int) t / (int) fade_ms);
}

// ---------------------------------------------------------------- battery
// Rough Li-ion open-circuit curve (cell volts -> %), linear in between.
// 0 % is where the board cuts out (~3.40 V, estimated), not the cell's
// own empty point.
// The board's battery_voltage reads the supply rail (empirically scaled, see
// common/board.yaml): the cell voltage on battery (<= ~4.2 V), ~4.55-4.7 V
// on USB. The limit leaves room for the noisier low end of the estimate.
constexpr float USB_VOLTS = 4.32f;

inline bool on_usb(float volts) { return volts > USB_VOLTS; }

// -1 when unknown (NaN, zero, negative) or on USB.
inline int battery_pct(float volts) {
  static const float V[] = {3.40f, 3.45f, 3.68f, 3.74f, 3.77f, 3.79f, 3.82f, 3.87f, 3.92f, 4.00f, 4.10f, 4.20f};
  static const int P[] = {0, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
  const int n = sizeof V / sizeof V[0];
  if (std::isnan(volts) || volts <= 0.5f || on_usb(volts)) return -1;
  if (volts <= V[0]) return 0;
  if (volts >= V[n - 1]) return 100;
  for (int i = 1; i < n; i++) {
    if (volts <= V[i]) {
      float t = (volts - V[i - 1]) / (V[i] - V[i - 1]);
      return (int) std::lround(P[i - 1] + t * (P[i] - P[i - 1]));
    }
  }
  return 100;
}

// "Battery low" with hysteresis: on below `low_pct`, off again only at
// `low_pct + hyst` or more, or at once on USB. Unknown readings keep the
// current state.
// What the swipe-down battery panel shows for a battery_voltage reading.
struct BatteryView {
  bool known{false};  // a reading exists
  bool usb{false};    // on USB power: the cell is not measured
  int pct{-1};        // 0..100 on battery, -1 otherwise
  bool low{false};    // below the low threshold (red bar)
  bool mid{false};    // below 2 x the low threshold (amber bar)
  std::string status, detail;
};

inline BatteryView battery_view(float volts, int low_pct) {
  BatteryView v;
  if (std::isnan(volts) || volts <= 0.5f) {
    v.status = "Battery unknown";
    v.detail = "No reading yet";
    return v;
  }
  v.known = true;
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.2f V", volts);
  if (on_usb(volts)) {
    v.usb = true;
    v.status = "On USB power";
    v.detail = "Level shows when unplugged";
    return v;
  }
  v.pct = battery_pct(volts);
  v.low = v.pct < low_pct;
  v.mid = !v.low && v.pct < 2 * low_pct;
  v.status = v.low ? "Battery low" : "On battery";
  v.detail = buf;
  return v;
}

// One line for the boot screen: "Battery 58 %", "On USB power", or empty
// while there is no reading yet.
inline std::string splash_battery_line(const BatteryView &v) {
  if (!v.known) return "";
  if (v.usb) return "On USB power";
  return "Battery " + std::to_string(v.pct) + " %";
}

// Battery empty guard. Near the end the 3.3 V regulator runs out of
// headroom; the reading then bottoms out and climbs again (the ADC's own
// supply sags) while the cell keeps falling, the screen flickers, and the
// cell protection finally cuts the power until USB is plugged in. Two
// readings below CRIT_VOLTS (calibrated) on battery, without one at
// CRIT_CLEAR or more in between, mean: stop now (deep sleep).
constexpr float CRIT_VOLTS = 3.42f;
constexpr float CRIT_CLEAR = 3.50f;

class BatteryGuard {
 public:
  // True once the battery counts as empty.
  bool update(float volts) {
    if (std::isnan(volts) || volts <= 0.5f) return below_ >= 2;
    if (on_usb(volts)) below_ = 0;
    else if (volts < CRIT_VOLTS) below_++;
    else if (volts >= CRIT_CLEAR) below_ = 0;
    return below_ >= 2;
  }

 private:
  int below_{0};
};

// After an empty-battery deep sleep: may it start normally again?
inline bool battery_recovered(float volts) {
  if (std::isnan(volts) || volts <= 0.5f) return true;  // no reading: don't trap it
  return on_usb(volts) || volts >= CRIT_CLEAR;
}

// Why the knob started, for the "Last Shutdown" entity. A cold start
// (power-on reset) is either the power switch or a battery that ran out;
// the last battery voltage saved to flash before it went off tells which.
enum class StartKind { POWER_ON, BROWNOUT, CRASH, WATCHDOG, SOFTWARE, DEEP_SLEEP, OTHER };

constexpr float EMPTY_VOLTS = 3.45f;  // below this a cold start means "ran out"

inline std::string start_cause(StartKind k, float last_volts) {
  const bool known = !std::isnan(last_volts) && last_volts > 0.5f;
  char v[48] = "";
  if (known) {
    if (on_usb(last_volts))
      std::snprintf(v, sizeof v, " (was on USB)");
    else
      std::snprintf(v, sizeof v, " at %.2f V (%d %%)", last_volts, battery_pct(last_volts));
  }
  switch (k) {
    case StartKind::POWER_ON:
      if (!known) return "Power on";
      if (!on_usb(last_volts) && last_volts < EMPTY_VOLTS) return std::string("Battery empty") + v;
      return std::string("Power switch") + v;
    case StartKind::BROWNOUT: return std::string("Brownout") + v;
    case StartKind::CRASH: return std::string("Crash") + v;
    case StartKind::WATCHDOG: return std::string("Watchdog") + v;
    case StartKind::SOFTWARE: return "Restart (update or software)";
    case StartKind::DEEP_SLEEP: return "Deep sleep wake-up";
    default: return std::string("Other") + v;
  }
}

// Save the voltage to flash only on a real change (flash wear).
inline bool volts_worth_saving(float saved, float now) {
  if (std::isnan(now) || now <= 0.5f) return false;
  return std::isnan(saved) || std::fabs(now - saved) >= 0.0195f;  // 0.02 V, float-safe
}

class BatteryAlarm {
 public:
  // Returns the (possibly new) state.
  bool update(float volts, int low_pct, int hyst = 5) {
    if (std::isnan(volts) || volts <= 0.5f) return low_;
    if (on_usb(volts)) {
      low_ = false;
      return low_;
    }
    int pct = battery_pct(volts);
    if (pct < 0) return low_;
    if (!low_ && pct < low_pct) low_ = true;
    else if (low_ && pct >= low_pct + hyst) low_ = false;
    return low_;
  }
  bool low() const { return low_; }

 private:
  bool low_{false};
};

// ---------------------------------------------------------------- time
// Days since 1970-01-01 for a proleptic Gregorian date (H. Hinnant).
inline int64_t days_from_civil(int y, int m, int d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

// HA timestamps as the ESPHome integration sends them (Python str(datetime)):
// "2026-12-10 16:50:46.234797+00:00"; ISO "T", "Z", "+0100" and no
// fraction are accepted too. A missing offset means UTC. Epoch ms.
inline bool parse_ha_time(const std::string &s, int64_t *epoch_ms) {
  int y, mo, d, h, mi, sec, n = 0;
  if (std::sscanf(s.c_str(), "%4d-%2d-%2d%*1[ T]%2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &sec, &n) != 6 || n == 0)
    return false;
  if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || sec > 60) return false;
  size_t i = (size_t) n;
  int ms = 0;
  if (i < s.size() && s[i] == '.') {
    int scale = 100;
    for (i++; i < s.size() && s[i] >= '0' && s[i] <= '9'; i++) {
      ms += (s[i] - '0') * scale;
      scale /= 10;
    }
  }
  int off_min = 0;
  if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
    int sign = s[i] == '-' ? -1 : 1, oh = 0, om = 0;
    const char *p = s.c_str() + i + 1;
    if (std::sscanf(p, "%2d:%2d", &oh, &om) != 2 && std::sscanf(p, "%2d%2d", &oh, &om) != 2) return false;
    off_min = sign * (oh * 60 + om);
  } else if (i < s.size() && s[i] != 'Z') {
    return false;
  }
  int64_t secs = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + sec - off_min * 60;
  *epoch_ms = secs * 1000 + ms;
  return true;
}

// ---------------------------------------------------------------- progress
// Track position now, in ms: HA's media_position (s) was true at
// `updated_ms` (epoch ms); while playing it advances with the clock.
// Without a clock (now_ms <= 0) or timestamp the reported position is used.
// Clamped to 0..duration. -1 when unknown.
inline int64_t progress_ms(float pos_s, int64_t updated_ms, int64_t now_ms, float duration_s, bool playing) {
  if (std::isnan(pos_s) || pos_s < 0 || std::isnan(duration_s) || duration_s <= 0) return -1;
  int64_t dur = (int64_t) (duration_s * 1000.0f);
  int64_t pos = (int64_t) (pos_s * 1000.0f);
  if (playing && now_ms > 0 && updated_ms > 0 && now_ms > updated_ms) pos += now_ms - updated_ms;
  if (pos > dur) pos = dur;
  return pos;
}

// 0..scale for a bar; -1 when unknown.
inline int progress_scaled(int64_t pos_ms, float duration_s, int scale) {
  if (pos_ms < 0 || std::isnan(duration_s) || duration_s <= 0) return -1;
  int64_t dur = (int64_t) (duration_s * 1000.0f);
  if (pos_ms >= dur) return scale;
  return (int) (pos_ms * scale / dur);
}

// ---------------------------------------------------------------- redraw bands
// LVGL renders and flushes everything invalidated in one refresh, inside the
// main loop: a full-screen redraw (new art, pause shade, ring brightness)
// blocked the loop for 60-85 ms. Instead each refresh draws one band of rows
// of about `max_px` pixels and leaves the rest for the next refreshes, so the
// loop (touch, knob, API) runs between bands. `cursor` is the row the next
// band starts at or after, so the bands keep moving down the screen even while
// new invalidations keep arriving near the top.
struct Rect {
  int32_t x1, y1, x2, y2;  // inclusive, as lv_area_t
};

inline int64_t rect_px(const Rect &r) {
  if (r.x2 < r.x1 || r.y2 < r.y1) return 0;
  return (int64_t) (r.x2 - r.x1 + 1) * (r.y2 - r.y1 + 1);
}

struct Band {
  int32_t y1, y2;  // rows drawn this refresh
  bool split;      // false: draw everything as it is
};

// Rows are even (LVGL's rounder here aligns areas to 2 px).
inline Band plan_band(const Rect *areas, int n, int32_t cursor, int64_t max_px, int32_t min_rows = 16) {
  if (n <= 0) return {0, -1, false};
  int64_t total = 0;
  int32_t x1 = areas[0].x1, x2 = areas[0].x2, ymin = areas[0].y1, ymax = areas[0].y2;
  for (int i = 0; i < n; i++) {
    total += rect_px(areas[i]);
    if (areas[i].x1 < x1) x1 = areas[i].x1;
    if (areas[i].x2 > x2) x2 = areas[i].x2;
    if (areas[i].y1 < ymin) ymin = areas[i].y1;
    if (areas[i].y2 > ymax) ymax = areas[i].y2;
  }
  if (total <= max_px) return {ymin, ymax, false};
  const int32_t width = x2 - x1 + 1;
  int32_t rows = width > 0 ? (int32_t) (max_px / width) : min_rows;
  if (rows < min_rows) rows = min_rows;
  rows &= ~1;
  // First row at or after the cursor that needs drawing; wrap to the top.
  bool found = false;
  int32_t start = 0;
  for (int i = 0; i < n; i++) {
    if (areas[i].y2 < cursor) continue;
    int32_t s = areas[i].y1 > cursor ? areas[i].y1 : cursor;
    if (!found || s < start) start = s;
    found = true;
  }
  if (!found) start = ymin;
  const int32_t end = start + rows - 1;
  // One band covers it all after all (e.g. one tall narrow area).
  if (start <= ymin && end >= ymax) return {ymin, ymax, false};
  return {start, end, true};
}

// The part of `r` inside the band's rows (`*keep`, false when none) and the
// parts above and below it (`deferred`, 0..2 of them).
inline bool split_rect(const Rect &r, const Band &b, Rect *keep, Rect deferred[2], int *ndeferred) {
  *ndeferred = 0;
  if (r.y1 < b.y1) deferred[(*ndeferred)++] = {r.x1, r.y1, r.x2, r.y2 < b.y1 ? r.y2 : b.y1 - 1};
  if (r.y2 > b.y2) deferred[(*ndeferred)++] = {r.x1, r.y1 > b.y2 ? r.y1 : b.y2 + 1, r.x2, r.y2};
  if (r.y2 < b.y1 || r.y1 > b.y2) return false;
  *keep = {r.x1, r.y1 > b.y1 ? r.y1 : b.y1, r.x2, r.y2 < b.y2 ? r.y2 : b.y2};
  return true;
}

// ---------------------------------------------------------------- refresh
// Periodic homeassistant.update_entity (HA's Spotify integration itself only
// polls every ~30 s): only while the screen is on and something is loaded,
// at most once per `interval_ms` since the last refresh (`last_ms`, 0 =
// never; a refresh after a local action counts too).
inline bool refresh_due(uint32_t now, uint32_t last_ms, uint32_t interval_ms, bool screen_on, PlayState s) {
  if (!screen_on || !has_media(s)) return false;
  return last_ms == 0 || now - last_ms >= interval_ms;
}

// ---------------------------------------------------------------- modes
// Boolean attributes arrive as "on"/"off" (HA's ESPHome integration).
inline bool parse_on(const std::string &s) { return iequals(s, "on") || iequals(s, "true"); }

enum class Repeat { OFF = 0, ALL, ONE };

inline Repeat parse_repeat(const std::string &s) {
  if (iequals(s, "all") || iequals(s, "context")) return Repeat::ALL;
  if (iequals(s, "one") || iequals(s, "track")) return Repeat::ONE;
  return Repeat::OFF;
}

// The playlist name ("Liked Songs"), cut to `max_chars`; empty without a playlist.
inline std::string playlist_line(const std::string &playlist, size_t max_chars) {
  if (is_null_text(playlist)) return "";
  std::string clean = utf8_clean(playlist);
  if (clean.empty()) return "";
  return utf8_ellipsize(clean, max_chars);
}

// ---------------------------------------------------------------- model
// What the device knows about the player, written by the source package
// (source_ha.yaml), read by the UI. Plain data.
// ---------------------------------------------------------------- volume steps
// For a Spotify device whose volume is better driven by key presses (NVIDIA
// Shield: Spotify's absolute volume becomes a slow train of CEC steps), each
// detent becomes one volume_up/volume_down on another HA media_player (the
// Android TV Remote entity), like the physical remote. Steps go out at most
// one per `gap_ms`. The latest input wins: turning back cancels what is
// queued the other way, and steps not sent within `expire_ms` of the last
// detent are dropped, so the volume stops soon after the knob does.
struct StepSender {
  int pending{0};
  uint32_t last_ms{0};        // last step sent
  uint32_t last_input_ms{0};  // last detent
  bool sent_any{false};

  void add(int dir, int max_pending, uint32_t now) {
    if (dir == 0) return;
    last_input_ms = now;
    if ((dir > 0 && pending < 0) || (dir < 0 && pending > 0)) pending = 0;
    pending += dir > 0 ? 1 : -1;
    if (pending > max_pending) pending = max_pending;
    if (pending < -max_pending) pending = -max_pending;
  }
  // +1 / -1: send one step now; 0: nothing to send.
  int poll(uint32_t now, uint32_t gap_ms, uint32_t expire_ms) {
    if (pending == 0) return 0;
    if (now - last_input_ms > expire_ms) {
      pending = 0;  // stale: the knob stopped a while ago
      return 0;
    }
    if (sent_any && now - last_ms < gap_ms) return 0;
    sent_any = true;
    last_ms = now;
    const int d = pending > 0 ? 1 : -1;
    pending -= d;
    return d;
  }
  void clear() { pending = 0; }
};

inline StepSender &stepper() {
  static StepSender s;
  return s;
}

// True when the playing Spotify device is the one configured for steps.
inline bool is_step_source(const std::string &source, const std::string &step_source) {
  return !step_source.empty() && source == step_source;
}

// HA media_player supported_features bit for volume_set. Spotify clears it
// while playing on a device that refuses remote volume (phones).
constexpr uint32_t FEATURE_VOLUME_SET = 1u << 2;
inline bool can_set_volume(float features) {
  if (std::isnan(features) || features < 0.0f) return true;  // unknown: try
  return (static_cast<uint32_t>(features) & FEATURE_VOLUME_SET) != 0;
}

struct Player {
  PlayState state{PlayState::UNKNOWN};
  bool volume_ok{true};  // the playing device accepts volume_set
  std::string title, artist, album, source, picture, playlist;
  std::vector<std::string> sources;
  std::string art_loaded;  // URL currently being shown / downloaded
  int volume{-1};          // shown volume, 0..100, -1 unknown
  int remote_volume{-1};   // last value from the source
  bool shuffle{false};
  Repeat repeat{Repeat::OFF};
  bool modes_known{false};  // shuffle/repeat reported (HA mode only)
  float position_s{NAN}, duration_s{NAN};
  int64_t position_at_ms{0};  // epoch ms when position_s was true, 0 unknown
};

inline Player &player() {
  static Player p;
  return p;
}

inline VolumeSender &sender() {
  static VolumeSender s;
  return s;
}

// ---------------------------------------------------------------- browse list
// Swipe-up list over media_player.browse_media. HA trims the response with
// a response_template (source_ha.yaml) to lines:
//   M|<directory title>
//   <p|-><e|->|<media_content_type>|<media_content_id>|<title>
// (p = can_play, e = can_expand; the title is the rest of the line and may
// contain '|').
struct BrowseItem {
  std::string type, id, title;
  bool can_play{false}, can_expand{false};
};

// Returns false when the body is not in that format. At most `max_items`.
inline bool parse_browse(const std::string &body, std::string &title, std::vector<BrowseItem> &items,
                         size_t max_items) {
  items.clear();
  title.clear();
  size_t pos = 0;
  bool header = false;
  while (pos < body.size()) {
    size_t eol = body.find('\n', pos);
    if (eol == std::string::npos) eol = body.size();
    std::string line = body.substr(pos, eol - pos);
    pos = eol + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    size_t a = 0;
    while (a < line.size() && line[a] == ' ') a++;
    line.erase(0, a);
    if (line.empty()) continue;
    if (!header) {
      if (line.compare(0, 2, "M|") != 0) return false;
      title = utf8_clean(line.substr(2));
      header = true;
      continue;
    }
    size_t p1 = line.find('|');
    size_t p2 = p1 == std::string::npos ? p1 : line.find('|', p1 + 1);
    size_t p3 = p2 == std::string::npos ? p2 : line.find('|', p2 + 1);
    if (p3 == std::string::npos) continue;  // malformed row: skip it
    BrowseItem it;
    std::string flags = line.substr(0, p1);
    it.can_play = flags.find('p') != std::string::npos;
    it.can_expand = flags.find('e') != std::string::npos;
    it.type = line.substr(p1 + 1, p2 - p1 - 1);
    it.id = line.substr(p2 + 1, p3 - p2 - 1);
    it.title = utf8_clean(line.substr(p3 + 1));
    if (it.id.empty() || it.type.empty() || (!it.can_play && !it.can_expand)) continue;
    if (items.size() >= max_items) break;
    items.push_back(it);
  }
  return header;
}

// Swipe-up list: the user's Spotify playlists. Opening reuses a recent
// list (no request); otherwise it shows "loading" and the caller sends a
// browse request with the id from request().
struct Browser {
  bool open{false};
  bool loading{false};
  bool failed{false};
  uint32_t seq{0};  // id of the newest request; older responses are dropped
  std::string title{"Playlists"};
  std::vector<BrowseItem> items;
  int index{0};
  uint32_t fetched_ms{0};  // millis() of the last good response
  bool have{false};

  int count() const { return (int) items.size(); }

  // Open the list. True when a (re)fetch is needed: nothing cached, the
  // last attempt failed, or the cache is older than `max_age_ms`.
  bool open_list(uint32_t now, uint32_t max_age_ms) {
    open = true;
    index = 0;
    if (have && !failed && now - fetched_ms < max_age_ms) {
      loading = false;
      return false;
    }
    return true;
  }

  // Start a fetch; returns the request id to pass along.
  uint32_t request() {
    loading = true;
    failed = false;
    items.clear();
    index = 0;
    return ++seq;
  }

  void close() {
    open = false;
    if (loading) {  // an answer after closing is dropped; fetch again next time
      loading = false;
      seq++;
    }
  }

  // Knob: returns true at an end stop.
  bool step(int delta) {
    bool lim;
    index = step_index(index, delta, count(), &lim);
    return lim;
  }

  // Tap on the current row: true with *out set when it can be played.
  bool choose(BrowseItem *out) const {
    if (loading || index < 0 || index >= count()) return false;
    if (!items[index].can_play) return false;
    *out = items[index];
    return true;
  }

  // A response arrived. False when stale (closed, newer request) or bad.
  bool apply(uint32_t id, const std::string &body, size_t max_items, uint32_t now) {
    if (!open || id != seq || !loading) return false;
    loading = false;
    std::string t;
    std::vector<BrowseItem> got;
    if (!parse_browse(body, t, got, max_items)) {
      failed = true;
      return false;
    }
    items = got;
    index = 0;
    have = true;
    fetched_ms = now;
    return true;
  }

  void fail(uint32_t id) {
    if (id != seq) return;
    loading = false;
    failed = true;
    items.clear();
    index = 0;
  }

  // Text of row `k` (any index; out of range is empty).
  std::string row_text(int k, size_t max_chars) const {
    if (k < 0 || k >= count()) return "";
    const BrowseItem &it = items[k];
    return utf8_ellipsize(it.title.empty() ? std::string("?") : it.title, max_chars);
  }

  // Header: title, or a loading / error / empty note.
  std::string header() const {
    if (loading) return title + " \xE2\x80\xA6";
    if (failed) return "Couldn't load";
    if (items.empty()) return "No playlists";
    return title;
  }

  // "3 / 20" counter.
  std::string counter() const {
    if (items.empty()) return "";
    char buf[24];
    std::snprintf(buf, sizeof buf, "%d / %d", index + 1, count());
    return buf;
  }
};

inline Browser &browser() {
  static Browser b;
  return b;
}

// ---- SD commands (media_knob_sd.h)
// CRC7 of an SD command frame (polynomial x^7 + x^3 + 1).
inline uint8_t sd_crc7(const uint8_t *data, int len) {
  uint8_t crc = 0;
  for (int i = 0; i < len; i++) {
    for (int b = 7; b >= 0; b--) {
      const int x = ((crc >> 6) ^ (data[i] >> b)) & 1;
      crc = (uint8_t) ((crc << 1) & 0x7F);
      if (x) crc ^= 0x09;
    }
  }
  return crc;
}

// The 6 bytes of command `index` with its argument, CRC and end bit.
inline void sd_frame(uint8_t index, uint32_t arg, uint8_t out[6]) {
  out[0] = (uint8_t) (0x40 | index);
  out[1] = (uint8_t) (arg >> 24);
  out[2] = (uint8_t) (arg >> 16);
  out[3] = (uint8_t) (arg >> 8);
  out[4] = (uint8_t) arg;
  out[5] = (uint8_t) ((sd_crc7(out, 5) << 1) | 1);
}

}  // namespace media_knob

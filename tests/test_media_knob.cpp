#include <algorithm>
#include <vector>
// Native tests for media_knob_logic.h. Run: tests/run.sh
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "../media_knob_logic.h"

static int failures = 0;
#define CHECK(cond)                                               \
  do {                                                            \
    if (!(cond)) {                                                \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                 \
    }                                                             \
  } while (0)

using namespace media_knob;

static void test_volume_step() {
  VolStep r = step_volume(50, 1, 2);
  CHECK(r.pct == 52 && !r.limit);
  r = step_volume(50, -3, 2);
  CHECK(r.pct == 44 && !r.limit);
  r = step_volume(99, 1, 2);  // clamps at the top and bumps
  CHECK(r.pct == 100 && r.limit);
  r = step_volume(100, 1, 2);  // pushing past the end
  CHECK(r.pct == 100 && r.limit);
  r = step_volume(2, -1, 2);  // reaching 0 bumps
  CHECK(r.pct == 0 && r.limit);
  r = step_volume(0, -1, 2);
  CHECK(r.pct == 0 && r.limit);
  r = step_volume(0, 1, 2);  // leaving the end stop is fine
  CHECK(r.pct == 2 && !r.limit);
  r = step_volume(-1, 1, 2);  // unknown volume does not move
  CHECK(r.pct == -1 && !r.limit);
  r = step_volume(80, 1, 2, 80);  // custom max
  CHECK(r.pct == 80 && r.limit);
  r = step_volume(50, 0, 2);
  CHECK(r.pct == 50 && !r.limit);
}

static void test_volume_conv() {
  CHECK(level_to_pct(0.42f) == 42);
  CHECK(level_to_pct(0.0f) == 0);
  CHECK(level_to_pct(1.0f) == 100);
  CHECK(level_to_pct(1.7f) == 100);
  CHECK(level_to_pct(NAN) == -1);
  CHECK(level_to_pct(0.005f) == 1);  // rounds
  CHECK(pct_to_level(42) == "0.42");
  CHECK(pct_to_level(5) == "0.05");
  CHECK(pct_to_level(100) == "1.00");
  CHECK(pct_to_level(0) == "0.00");
  CHECK(pct_to_level(130) == "1.00");
  CHECK(pct_to_level(-4) == "0.00");
}

static void test_sender() {
  VolumeSender s(350, 1000, 1500);
  CHECK(!s.busy(0));  // never touched: readback applies
  CHECK(s.poll(10) == -1);

  // First change goes out at once.
  s.set(52, 100);
  CHECK(s.busy(100));
  CHECK(s.poll(100) == 52);
  // Spinning: values coalesce until the interval has passed.
  s.set(54, 150);
  s.set(56, 200);
  CHECK(s.poll(300) == -1);
  CHECK(s.poll(449) == -1);
  CHECK(s.poll(450) == 56);
  s.set(58, 500);
  CHECK(s.poll(700) == -1);
  CHECK(s.poll(800) == 58);
  // Knob stopped: settle resend of the final value, once.
  CHECK(s.poll(1500) == -1);
  CHECK(s.poll(1800) == 58);
  CHECK(s.poll(2900) == -1);
  CHECK(s.poll(9000) == -1);
  // Readback held for hold_ms after the last send.
  CHECK(s.busy(3000));
  CHECK(!s.busy(3301));

  // A new change during the settle wait cancels the pending resend and
  // sends at once (interval long passed).
  VolumeSender t(350, 1000, 1500);
  t.set(10, 1000);
  CHECK(t.poll(1000) == 10);
  CHECK(t.poll(1500) == -1);
  t.set(12, 1600);
  CHECK(t.poll(1600) == 12);
  CHECK(t.poll(2599) == -1);
  CHECK(t.poll(2600) == 12);  // one settle resend, of the newest value

  // cancel() drops everything in flight.
  VolumeSender u(350, 1000, 0);
  u.set(30, 0);
  CHECK(u.poll(0) == 30);
  u.set(32, 10);
  u.cancel();
  CHECK(u.poll(5000) == -1);
  CHECK(!u.busy(5000));

  // millis() wrap-around.
  VolumeSender w(350, 1000, 1500);
  uint32_t near = 0xFFFFFF00u;
  w.set(40, near);
  CHECK(w.poll(near) == 40);
  w.set(42, near + 10);
  CHECK(w.poll(near + 100) == -1);
  CHECK(w.poll(near + 400) == 42);  // wrapped past 0
  CHECK(w.target() == 42);
}

static void test_state() {
  CHECK(parse_state("playing") == PlayState::PLAYING);
  CHECK(parse_state("Playing") == PlayState::PLAYING);  // playerctl
  CHECK(parse_state("paused") == PlayState::PAUSED);
  CHECK(parse_state("Stopped") == PlayState::IDLE);
  CHECK(parse_state("idle") == PlayState::IDLE);
  CHECK(parse_state("off") == PlayState::OFF);
  CHECK(parse_state("unavailable") == PlayState::UNKNOWN);
  CHECK(parse_state("") == PlayState::UNKNOWN);
  CHECK(has_media(PlayState::PAUSED));
  CHECK(!has_media(PlayState::IDLE));
  CHECK(art_shade_opa(PlayState::PLAYING) == 0);
  CHECK(art_shade_opa(PlayState::PAUSED) > 0);
  CHECK(art_shade_opa(PlayState::IDLE) > art_shade_opa(PlayState::PAUSED));
}

static void test_art_url() {
  const std::string pic = "/api/media_player_proxy/media_player.spotify_yourname?token=abc&cache=1f2e";
  CHECK(art_url("https://ha.example.com", pic) ==
        "https://ha.example.com/api/media_player_proxy/media_player.spotify_yourname?token=abc&cache=1f2e");
  CHECK(art_url("https://ha.example.com/", pic) == art_url("https://ha.example.com", pic));
  CHECK(art_url("http://10.0.0.2:8765", "art?v=1") == "http://10.0.0.2:8765/art?v=1");
  CHECK(art_url("https://ha.example.com", "https://i.scdn.co/image/ab67") == "https://i.scdn.co/image/ab67");
  CHECK(art_url("https://ha.example.com", "") == "");
  CHECK(art_url("https://ha.example.com", "None") == "");
  CHECK(art_url("https://ha.example.com", "unknown") == "");
  CHECK(art_url("", pic) == "");
}

static void test_art_scale() {
  CHECK(art_jpeg_scale(640, 640, 360) == 2);  // Spotify: decode at 320
  CHECK(art_jpeg_scale(300, 300, 360) == 1);  // small: full size, upscaled
  CHECK(art_jpeg_scale(360, 360, 360) == 1);
  CHECK(art_jpeg_scale(720, 720, 360) == 2);
  CHECK(art_jpeg_scale(1280, 1280, 360) == 4);
  CHECK(art_jpeg_scale(3000, 3000, 360) == 8);  // capped at 1/8
  CHECK(art_jpeg_scale(1280, 640, 360) == 2);   // shorter side decides
  CHECK(art_jpeg_scale(0, 640, 360) == 1);
  CHECK(art_scaled_dim(640, 2) == 320);
  CHECK(art_scaled_dim(641, 2) == 321);
  CHECK(art_scaled_dim(300, 1) == 300);
  ArtCrop c = art_center_crop(400, 300);
  CHECK(c.side == 300 && c.x0 == 50 && c.y0 == 0);
  c = art_center_crop(320, 320);
  CHECK(c.side == 320 && c.x0 == 0 && c.y0 == 0);
  c = art_center_crop(300, 401);
  CHECK(c.side == 300 && c.x0 == 0 && c.y0 == 50);
}

static void test_art_taps() {
  ArtTap t[400];
  art_taps(360, 360, t);  // same size: identity
  bool ident = true;
  for (int d = 0; d < 360; d++) ident = ident && t[d].i0 == d && t[d].w == 0;
  CHECK(ident);
  art_taps(320, 360, t);  // 320 -> 360 upscale
  CHECK(t[0].i0 == 0 && t[0].w == 0);          // left edge clamps
  CHECK(t[359].i0 == 319 && t[359].i1 == 319);  // right edge clamps
  bool ok = true;
  for (int d = 0; d < 360; d++) {
    ok = ok && t[d].i0 >= 0 && t[d].i1 < 320 && t[d].i1 >= t[d].i0 && t[d].w <= 31;
    if (d) ok = ok && t[d].i0 >= t[d - 1].i0;  // monotonic
  }
  CHECK(ok);
  art_taps(640, 360, t);  // downscale stays in range too
  ok = true;
  for (int d = 0; d < 360; d++) ok = ok && t[d].i0 >= 0 && t[d].i1 < 640;
  CHECK(ok);
}

static void test_art_resample() {
  // Blends: endpoints exact, midpoint between, channels independent.
  CHECK(rgb565_lerp(0xF800, 0x001F, 0) == 0xF800);
  CHECK(rgb565_lerp(0xF800, 0x001F, 32) == 0x001F);
  uint16_t m = rgb565_lerp(0x0000, 0xFFFF, 16);
  CHECK(((m >> 11) & 31) == 15 && ((m >> 5) & 63) == 31 && (m & 31) == 15);
  CHECK(rgb565_lerp(0x07E0, 0x07E0, 9) == 0x07E0);  // green kept exactly

  // Uniform colour stays uniform; a crop picks the centre square.
  static uint16_t src[40 * 32];
  for (int y = 0; y < 32; y++)
    for (int x = 0; x < 40; x++) src[y * 40 + x] = (x < 4 || x >= 36) ? 0xFFFF : 0x1234;
  static uint16_t dst[36 * 36];
  ArtTap taps[36];
  art_resample(src, 40, art_center_crop(40, 32), dst, 36, taps);
  bool uniform = true;
  for (int i = 0; i < 36 * 36; i++) uniform = uniform && dst[i] == 0x1234;
  CHECK(uniform);  // the white side bars are cropped away

  // Same size: an exact copy.
  for (int i = 0; i < 36 * 36; i++) dst[i] = 0;
  static uint16_t sq[36 * 36];
  for (int i = 0; i < 36 * 36; i++) sq[i] = (uint16_t) (i * 2654435761u >> 16);
  art_resample(sq, 36, art_center_crop(36, 36), dst, 36, taps);
  CHECK(std::memcmp(sq, dst, sizeof sq) == 0);
}

static void test_art_jobs() {
  ArtJobs j;
  char url[ART_URL_MAX];
  uint32_t g = 0;
  CHECK(!j.take(url, &g));  // nothing requested
  CHECK(j.request("http://ha/a"));
  CHECK(j.take(url, &g) && std::strcmp(url, "http://ha/a") == 0);
  CHECK(!j.stale(g));
  CHECK(!j.take(url, &g));  // taken once
  // Track changes mid-download: the running job is stale, the newest wins.
  uint32_t first = g;
  j.request("http://ha/b");
  j.request("http://ha/c");
  CHECK(j.stale(first));
  CHECK(j.take(url, &g) && std::strcmp(url, "http://ha/c") == 0);
  CHECK(!j.stale(g));
  // Empty URL cancels and gives the task nothing to fetch.
  j.request("");
  CHECK(j.stale(g));
  CHECK(!j.take(url, &g));
  // Too long: refused, and cancels the running job.
  std::string longurl(ART_URL_MAX, 'x');
  uint32_t before = j.gen;
  CHECK(!j.request(longurl.c_str()));
  CHECK(j.gen == before + 1);
  CHECK(!j.take(url, &g));
}

static void test_art_handoff() {
  ArtHandoff h;
  int buf = -1;
  CHECK(h.take(1, &buf) == ArtHandoff::NONE);
  int w = h.begin_write();
  CHECK(w == 0);
  h.publish(w, 1);
  CHECK(h.take(1, &buf) == ArtHandoff::SHOW && buf == 0 && h.shown == 0);
  CHECK(h.take(1, &buf) == ArtHandoff::NONE);  // shown once
  // Next job never writes the shown buffer.
  w = h.begin_write();
  CHECK(w == 1);
  h.publish(w, 2);
  // A newer request came in meanwhile: the old frame is dropped.
  CHECK(h.take(3, &buf) == ArtHandoff::NONE && h.shown == 0 && h.ready == -1);
  w = h.begin_write();
  CHECK(w == 1);
  h.publish(w, 3);
  CHECK(h.take(3, &buf) == ArtHandoff::SHOW && buf == 1 && h.shown == 1);
  CHECK(h.begin_write() == 0);
  // A ready frame not yet shown is dropped when the next job starts.
  h.publish(0, 4);
  CHECK(h.begin_write() == 0 && h.ready == -1);
  // Failures: only the current request's counts.
  h.fail(5);
  CHECK(h.take(6, &buf) == ArtHandoff::NONE);
  h.fail(6);
  CHECK(h.take(6, &buf) == ArtHandoff::FAILED);
  CHECK(h.take(6, &buf) == ArtHandoff::NONE);
  CHECK(ART_SIZE * ART_SIZE * 2 == 259200);  // one output buffer, bytes
}

static void test_utf8() {
  CHECK(utf8_length("abc") == 3);
  CHECK(utf8_length("blåbær") == 6);
  CHECK(utf8_length("\xE2\x80\xA6") == 1);
  CHECK(utf8_length("\xF0\x9F\x8E\xB5") == 1);  // emoji, 4 bytes
  CHECK(utf8_length("a\xFF" "b") == 3);          // invalid byte counts as one

  CHECK(utf8_ellipsize("Kort", 10) == "Kort");
  CHECK(utf8_ellipsize("Exactly ten", 11) == "Exactly ten");
  CHECK(utf8_ellipsize("Exactly ten!", 11) == "Exactly te\xE2\x80\xA6");
  // Never cuts inside æ/ø/å: 9 chars kept + ellipsis.
  CHECK(utf8_ellipsize("Æøå æøå æøå", 10) == "Æøå æøå æ\xE2\x80\xA6");
  CHECK(utf8_length(utf8_ellipsize("Æøå æøå æøå", 10)) == 10);
  // Trailing space before the cut is dropped.
  CHECK(utf8_ellipsize("Hei du der", 5) == "Hei\xE2\x80\xA6");
  CHECK(utf8_ellipsize("abc", 0) == "");
  CHECK(utf8_ellipsize("abcdef", 1) == "\xE2\x80\xA6");
  // Clean: newlines/tabs to spaces, collapsed, trimmed, invalid bytes '?'.
  CHECK(utf8_clean("  Line\none\t\ttwo  ") == "Line one two");
  CHECK(utf8_clean("bad\xC3(x") == "bad?(x");  // truncated sequence
  CHECK(utf8_clean("\xE2\x82") == "??");         // cut off at the end
  CHECK(utf8_clean("Sigur Rós") == "Sigur Rós");
  // Every result is valid UTF-8.
  std::string e = utf8_ellipsize("\xF0\x9F\x8E\xB5\xF0\x9F\x8E\xB5\xF0\x9F\x8E\xB5", 2);
  CHECK(e == "\xF0\x9F\x8E\xB5\xE2\x80\xA6");
}

static void test_list() {
  auto l = parse_list("['Kitchen', 'Office PC', 'Café']");
  CHECK(l.size() == 3 && l[0] == "Kitchen" && l[1] == "Office PC" && l[2] == "Café");
  l = parse_list("[\"Anna's iPhone\", 'Web Player (Chrome)']");
  CHECK(l.size() == 2 && l[0] == "Anna's iPhone" && l[1] == "Web Player (Chrome)");
  l = parse_list("['It\\'s', 'a\\\\b', 'tab\\there']");
  CHECK(l.size() == 3 && l[0] == "It's" && l[1] == "a\\b" && l[2] == "tab\there");
  l = parse_list("[\"Kitchen\",\"Bath\"]");  // JSON
  CHECK(l.size() == 2 && l[1] == "Bath");
  l = parse_list("['caf\\xe9', '\\u00e6']");
  CHECK(l.size() == 2 && l[0] == "café" && l[1] == "æ");
  CHECK(parse_list("[]").empty());
  CHECK(parse_list("").empty());
  CHECK(parse_list("Kitchen").empty());
  CHECK(parse_list("['open").empty());
  CHECK(parse_list("['a', 'b'").empty());
  CHECK(parse_list("[1, 2]").empty());

  std::vector<std::string> src{"Kitchen", "Office"};
  CHECK(find_index(src, "Office") == 1);
  CHECK(find_index(src, "Bath") == -1);

  bool lim;
  CHECK(step_index(0, 1, 3, &lim) == 1 && !lim);
  CHECK(step_index(2, 1, 3, &lim) == 2 && lim);
  CHECK(step_index(0, -1, 3, &lim) == 0 && lim);
  CHECK(step_index(0, 1, 0, &lim) == 0 && lim);
}

static void test_screen() {
  CHECK(screen_level(0, 60000, 300000) == Screen::ON);
  CHECK(screen_level(59999, 60000, 300000) == Screen::ON);
  CHECK(screen_level(60000, 60000, 300000) == Screen::DIM);
  CHECK(screen_level(300000, 60000, 300000) == Screen::OFF);
  // On USB (keep_on): never dims or goes off
  CHECK(screen_level(60000, 60000, 300000, true) == Screen::ON);
  CHECK(screen_level(UINT32_MAX, 60000, 300000, true) == Screen::ON);
  CHECK(screen_level(300000, 60000, 300000, false) == Screen::OFF);

  CHECK(ring_opa(0, 1200, 800, 90) == 255);
  CHECK(ring_opa(1200, 1200, 800, 90) == 255);
  CHECK(ring_opa(2000, 1200, 800, 90) == 90);
  CHECK(ring_opa(99999, 1200, 800, 90) == 90);
  uint8_t mid = ring_opa(1600, 1200, 800, 90);
  CHECK(mid < 255 && mid > 90);
  CHECK(ring_opa(5000, 1200, 0, 90) == 90);
}


static void test_battery() {
  CHECK(battery_pct(NAN) == -1);
  CHECK(battery_pct(0.0f) == -1);
  CHECK(battery_pct(4.42f) == -1);  // USB rail (x1.34 scale)
  CHECK(on_usb(4.42f) && on_usb(4.35f) && !on_usb(4.2f) && !on_usb(4.22f));
  CHECK(battery_pct(4.20f) == 100);
  CHECK(battery_pct(4.22f) == 100);
  CHECK(battery_pct(3.74f) == 20);
  CHECK(battery_pct(3.00f) == 0);
  CHECK(battery_pct(2.50f) == 0);
  // 0 % is the board's cutoff (~3.40 V estimated), not the cell's empty.
  CHECK(battery_pct(3.40f) == 0);
  CHECK(battery_pct(3.425f) > 0 && battery_pct(3.425f) < 5);
  // Calibrated USB rail (~4.55-4.7 V) vs a full cell (<= 4.2 V).
  CHECK(on_usb(4.55f) && !on_usb(4.30f));
  int mid = battery_pct(3.755f);  // between 20 and 30
  CHECK(mid > 20 && mid < 30);
  int prev = -1;  // monotonic
  for (float v = 3.0f; v <= 4.2f; v += 0.01f) {
    int p = battery_pct(v);
    CHECK(p >= prev);
    prev = p;
  }

  BatteryAlarm a;
  CHECK(!a.update(4.42f, 20));   // USB
  CHECK(!a.update(3.80f, 20));   // ~43 %
  CHECK(a.update(3.72f, 20));    // < 20 %: on
  CHECK(a.update(3.745f, 20));   // ~21 %: still on (hysteresis)
  CHECK(a.update(3.75f, 20));    // ~23 %: still on
  CHECK(!a.update(3.77f, 20));   // 30 %: off
  CHECK(a.update(3.70f, 20));
  CHECK(a.update(NAN, 20));      // unknown keeps the state
  CHECK(a.update(0.0f, 20));
  CHECK(!a.update(4.40f, 20));   // plugged in: off at once
  CHECK(!a.low());
}

static void test_battery_view() {
  BatteryView v = battery_view(NAN, 20);
  CHECK(!v.known && v.pct == -1 && v.status == "Battery unknown");
  v = battery_view(4.42f, 20);  // USB rail
  CHECK(v.known && v.usb && v.pct == -1 && !v.low && v.status == "On USB power");
  v = battery_view(4.03f, 20);
  CHECK(v.known && !v.usb && v.pct > 80 && v.pct < 90 && !v.low);
  CHECK(v.status == "On battery" && v.detail == "4.03 V" && !v.mid);
  v = battery_view(3.79f, 20);  // ~40 %: still green
  CHECK(!v.low && !v.mid && v.pct == 40);
  v = battery_view(3.77f, 20);  // 30 %: amber
  CHECK(!v.low && v.mid);
  v = battery_view(3.70f, 20);
  CHECK(v.low && !v.mid && v.pct < 20 && v.status == "Battery low");
}

static void test_splash_battery() {
  CHECK(splash_battery_line(battery_view(NAN, 20)).empty());
  CHECK(splash_battery_line(battery_view(4.42f, 20)) == "On USB power");
  BatteryView v = battery_view(3.86f, 20);
  CHECK(splash_battery_line(v) == "Battery " + std::to_string(v.pct) + " %");
  CHECK(v.pct > 0 && v.pct < 100);
}

static void test_start_cause() {
  CHECK(start_cause(StartKind::POWER_ON, NAN) == "Power on");
  CHECK(start_cause(StartKind::POWER_ON, 3.82f).rfind("Power switch at 3.82 V", 0) == 0);
  CHECK(start_cause(StartKind::POWER_ON, 3.30f).rfind("Battery empty at 3.30 V", 0) == 0);
  {
    // Empty guard: two readings below CRIT_VOLTS on battery.
    BatteryGuard g;
    CHECK(!g.update(3.45f));
    CHECK(!g.update(3.40f));        // first low reading
    CHECK(g.update(3.38f));         // second: empty
    BatteryGuard n;                 // noise: one dip, then recovered
    CHECK(!n.update(3.41f));
    CHECK(!n.update(3.52f));
    CHECK(!n.update(3.41f));
    BatteryGuard r;                 // the end-of-charge climb counts too
    CHECK(!r.update(3.40f));
    CHECK(!r.update(3.46f));        // climbing, but below CRIT_CLEAR
    CHECK(r.update(3.41f));
    BatteryGuard u;                 // USB resets
    CHECK(!u.update(3.40f));
    CHECK(!u.update(4.60f));
    CHECK(!u.update(3.40f));
    CHECK(!u.update(NAN));
    CHECK(battery_recovered(4.60f) && battery_recovered(3.55f) && battery_recovered(NAN));
    CHECK(!battery_recovered(3.45f));
  }
  // The calibrated cutoff reading counts as "ran out", not the switch.
  CHECK(start_cause(StartKind::POWER_ON, 3.40f).rfind("Battery empty at 3.40 V", 0) == 0);
  CHECK(start_cause(StartKind::POWER_ON, 4.40f) == "Power switch (was on USB)");
  CHECK(start_cause(StartKind::BROWNOUT, 3.78f).rfind("Brownout at 3.78 V", 0) == 0);
  CHECK(start_cause(StartKind::CRASH, 4.40f) == "Crash (was on USB)");
  CHECK(start_cause(StartKind::SOFTWARE, 3.9f) == "Restart (update or software)");
  CHECK(start_cause(StartKind::DEEP_SLEEP, 3.9f) == "Deep sleep wake-up");
  CHECK(volts_worth_saving(NAN, 3.80f));
  CHECK(!volts_worth_saving(3.80f, 3.81f));
  CHECK(volts_worth_saving(3.80f, 3.78f));
  CHECK(!volts_worth_saving(3.80f, NAN));
}

static void test_time() {
  int64_t t = 0;
  CHECK(parse_ha_time("1970-01-01 00:00:00+00:00", &t) && t == 0);
  CHECK(parse_ha_time("2026-12-10 16:50:46.234797+00:00", &t) && t == 1796921446234LL);
  CHECK(parse_ha_time("2026-12-10T16:50:46.234797+00:00", &t) && t == 1796921446234LL);
  CHECK(parse_ha_time("2026-12-10T17:50:46+01:00", &t) && t == 1796921446000LL);
  CHECK(parse_ha_time("2026-12-10T16:50:46Z", &t) && t == 1796921446000LL);
  CHECK(parse_ha_time("2026-12-10T17:50:46+0100", &t) && t == 1796921446000LL);
  CHECK(parse_ha_time("2026-12-10T16:50:46", &t) && t == 1796921446000LL);
  CHECK(parse_ha_time("2024-02-29 12:00:00.5-02:30", &t) && t == 1709217000500LL);
  CHECK(!parse_ha_time("", &t));
  CHECK(!parse_ha_time("None", &t));
  CHECK(!parse_ha_time("2026-13-10 16:50:46", &t));
  CHECK(!parse_ha_time("2026-12-10 16:50:46 junk", &t));
}

static void test_progress() {
  const int64_t at = 1796921446000LL;
  CHECK(progress_ms(143, at, at, 214, true) == 143000);
  CHECK(progress_ms(143, at, at + 10500, 214, true) == 153500);
  CHECK(progress_ms(143, at, at + 10500, 214, false) == 143000);  // paused
  CHECK(progress_ms(143, at, at + 999999, 214, true) == 214000);  // clamps
  CHECK(progress_ms(143, at, at - 5000, 214, true) == 143000);    // clock behind
  CHECK(progress_ms(143, at, 0, 214, true) == 143000);            // no clock
  CHECK(progress_ms(143, 0, at, 214, true) == 143000);            // no timestamp
  CHECK(progress_ms(NAN, at, at, 214, true) == -1);
  CHECK(progress_ms(10, at, at, NAN, true) == -1);
  CHECK(progress_ms(10, at, at, 0, true) == -1);
  CHECK(progress_scaled(107000, 214, 1000) == 500);
  CHECK(progress_scaled(0, 214, 1000) == 0);
  CHECK(progress_scaled(214000, 214, 1000) == 1000);
  CHECK(progress_scaled(-1, 214, 1000) == -1);
  CHECK(progress_scaled(5000, 0, 1000) == -1);
}

static void test_modes() {
  CHECK(parse_on("on") && parse_on("True") && !parse_on("off") && !parse_on(""));
  CHECK(parse_repeat("off") == Repeat::OFF);
  CHECK(parse_repeat("all") == Repeat::ALL);
  CHECK(parse_repeat("one") == Repeat::ONE);
  CHECK(parse_repeat("None") == Repeat::OFF);
  CHECK(playlist_line("Liked Songs", 40) == "Liked Songs");
  CHECK(playlist_line("None", 40).empty());
  CHECK(playlist_line("", 40).empty());
  std::string l = playlist_line("A very long playlist name that goes on", 24);
  CHECK(utf8_length(l) == 24);
  CHECK(l.compare(l.size() - 3, 3, "\xE2\x80\xA6") == 0);
  // Device name in the bottom gap: cut with an ellipsis
  CHECK(utf8_ellipsize("Office PC", 18) == "Office PC");
  CHECK(utf8_ellipsize("Smörgåsbord radio kitchen", 18) == "Smörgåsbord radio\xE2\x80\xA6");
}

static void test_browse_parse() {
  std::string title;
  std::vector<BrowseItem> items;
  const char *body =
      "M|Playlists\n"
      "pe|spotify://playlist|spotify:playlist:aaaa|Morning mix\n"
      "pe|spotify://playlist|spotify:playlist:bbbb|Road trip | summer 2026\n"
      "-e|spotify://current_user_saved_tracks|current_user_saved_tracks|Liked songs\n"
      "p-|spotify://track|spotify:track:4DSc|Skigard aldri evig\n"
      "garbage line\n"
      "--|spotify://x|x|neither\n"
      "p-|spotify://track||no id\n";
  CHECK(parse_browse(body, title, items, 20));
  CHECK(title == "Playlists");
  CHECK(items.size() == 4);
  CHECK(items[0].can_play && items[0].can_expand && items[0].id == "spotify:playlist:aaaa");
  CHECK(items[1].title == "Road trip | summer 2026");  // '|' in the title
  CHECK(!items[2].can_play && items[2].can_expand && items[2].type == "spotify://current_user_saved_tracks");
  CHECK(items[3].can_play && !items[3].can_expand);
  CHECK(parse_browse(body, title, items, 2) && items.size() == 2);  // capped
  CHECK(parse_browse("  M|Empty\r\n", title, items, 20) && title == "Empty" && items.empty());
  CHECK(!parse_browse("", title, items, 20));
  CHECK(!parse_browse("{\"x\":1}", title, items, 20));
  std::string many = "M|Liked\n";
  for (int i = 0; i < 50; i++) many += "p-|spotify://track|id" + std::to_string(i) + "|Song\n";
  CHECK(parse_browse(many, title, items, 20) && items.size() == 20 && items[19].id == "id19");
}

static void test_art_zoom_crop() {
  // 320x320 decoded cover: 3.5 % off every side (11 px), centred.
  ArtCrop c = art_zoom_crop(320, 320);
  CHECK(c.x0 == 11 && c.y0 == 11 && c.side == 298);
  CHECK(c.x0 + c.side + 11 == 320);  // the same off each side
  // Non-square: centre square first, then the zoom.
  c = art_zoom_crop(400, 300);
  CHECK(c.side == 300 - 2 * 10 && c.x0 == 50 + 10 && c.y0 == 10);
  // No zoom asked: plain centre crop.
  c = art_zoom_crop(320, 320, 0);
  CHECK(c.x0 == 0 && c.y0 == 0 && c.side == 320);
  // Tiny images are never zoomed into nothing.
  c = art_zoom_crop(8, 8);
  CHECK(c.side == 8);
}

static void test_step_sender() {
  StepSender st;
  CHECK(st.poll(0, 100, 400) == 0);  // nothing queued
  st.add(1, 6, 1000);
  st.add(1, 6, 1010);
  st.add(1, 6, 1020);
  CHECK(st.pending == 3);
  CHECK(st.poll(1020, 100, 400) == 1);  // first step goes at once
  CHECK(st.poll(1080, 100, 400) == 0);  // paced
  CHECK(st.poll(1120, 100, 400) == 1);
  st.add(-1, 6, 1130);                  // turning back cancels the up-steps
  CHECK(st.pending == -1);
  CHECK(st.poll(1230, 100, 400) == -1);
  for (int i = 0; i < 40; i++) st.add(1, 6, 2000 + i);  // fast spin: capped
  CHECK(st.pending == 6);
  CHECK(st.poll(2040, 100, 400) == 1);
  CHECK(st.poll(2140, 100, 400) == 1);
  // The knob stopped at 2039: steps still queued 400 ms later are dropped.
  CHECK(st.poll(2440, 100, 400) == 0 && st.pending == 0);
  // A little here and there does not build a backlog.
  st.add(1, 6, 5000);
  CHECK(st.poll(5000, 100, 400) == 1 && st.pending == 0);
  st.add(1, 6, 7000);
  CHECK(st.poll(7000, 100, 400) == 1 && st.pending == 0);
  st.clear();
  st.add(0, 6, 8000);
  CHECK(st.pending == 0);
  CHECK(is_step_source("Living room TV", "Living room TV"));
  CHECK(!is_step_source("Office PC", "Living room TV"));
  CHECK(!is_step_source("Living room TV", ""));
}

static void test_volume_feature() {
  // supported_features from HA: 444983 with volume_set, 444979 on a phone
  CHECK(can_set_volume(444983.0f));
  CHECK(!can_set_volume(444979.0f));
  CHECK(can_set_volume(NAN));  // unknown: allow, HA will refuse if needed
  CHECK(!can_set_volume(0.0f));
}

static void test_liked_songs_row() {
  // Liked Songs row injected first by the HA response template (can play,
  // cannot expand); choosing it plays the saved-tracks collection.
  Browser b;
  CHECK(b.open_list(1000, 300000));
  uint32_t id = b.request();
  CHECK(b.apply(id,
                "M|Playlists\n"
                "p-|spotify://current_user_saved_tracks|current_user_saved_tracks|Liked Songs\n"
                "pe|spotify://playlist|p1|One\n",
                20, 1100));
  CHECK(b.count() == 2 && b.row_text(0, 30) == "Liked Songs");
  BrowseItem it;
  CHECK(b.choose(&it) && it.type == "spotify://current_user_saved_tracks" &&
        it.id == "current_user_saved_tracks");
}

static void test_browser() {
  const char *body =
      "M|Playlists\npe|spotify://playlist|p1|One\npe|spotify://playlist|p2|Two\n"
      "pe|spotify://playlist|p3|A very long playlist name indeed\n";
  Browser b;
  CHECK(b.open_list(1000, 300000));  // nothing cached: fetch
  uint32_t id = b.request();
  CHECK(b.open && b.loading && b.count() == 0);
  CHECK(b.header() == "Playlists \xE2\x80\xA6");
  BrowseItem it;
  CHECK(!b.choose(&it));  // nothing while loading
  CHECK(b.counter().empty());
  CHECK(!b.apply(id + 1, body, 20, 1500));  // stale id
  CHECK(b.apply(id, body, 20, 1500));
  CHECK(!b.apply(id, body, 20, 1500));  // only once
  CHECK(!b.loading && b.count() == 3 && b.index == 0);
  CHECK(b.header() == "Playlists" && b.counter() == "1 / 3");
  // Knob clamps at both ends (end stop = true)
  CHECK(b.step(-1) && b.index == 0);
  CHECK(!b.step(1) && b.index == 1);
  CHECK(b.step(5) && b.index == 2);
  CHECK(b.counter() == "3 / 3");
  CHECK(b.choose(&it) && it.id == "p3" && it.type == "spotify://playlist");
  CHECK(b.row_text(2, 12) == "A very long\xE2\x80\xA6");
  CHECK(b.row_text(-1, 12).empty() && b.row_text(3, 12).empty());
  b.close();
  // Reopened soon: cached, starts at the top, no request
  CHECK(!b.open_list(60000, 300000) && b.open && b.index == 0 && b.count() == 3);
  b.close();
  // Old cache: fetch again
  CHECK(b.open_list(1500 + 300000, 300000));
  id = b.request();
  b.close();  // closed while loading: the answer is dropped
  CHECK(!b.apply(id, body, 20, 400000) && !b.open);
  CHECK(b.open_list(400000, 300000));  // and the next open fetches
  id = b.request();
  b.fail(id + 7);  // someone else's failure
  CHECK(b.loading);
  b.fail(id);
  CHECK(!b.loading && b.failed && b.count() == 0 && b.header() == "Couldn't load");
  CHECK(!b.choose(&it));
  b.close();
  CHECK(b.open_list(400100, 300000));  // a failure is never cached
  id = b.request();
  CHECK(!b.apply(id, "nonsense", 20, 400200) && b.failed);
  b.close();
  CHECK(b.open_list(400300, 300000));
  id = b.request();
  CHECK(b.apply(id, "M|Playlists\n", 20, 400400) && b.count() == 0);
  CHECK(b.header() == "No playlists");
  // Rows that cannot play are not chosen
  b.close();
  CHECK(b.open_list(400500, 300000) == false);
  b.items.push_back(BrowseItem{"spotify://x", "x", "dir", false, true});
  CHECK(!b.choose(&it));
}

static void test_refresh() {
  const uint32_t I = 5000;
  CHECK(refresh_due(100, 0, I, true, PlayState::PLAYING));  // never refreshed
  CHECK(!refresh_due(4000, 100, I, true, PlayState::PLAYING));
  CHECK(refresh_due(5100, 100, I, true, PlayState::PLAYING));
  CHECK(refresh_due(5100, 100, I, true, PlayState::PAUSED));
  CHECK(!refresh_due(5100, 100, I, false, PlayState::PLAYING));  // dimmed/off
  CHECK(!refresh_due(5100, 100, I, true, PlayState::IDLE));
  CHECK(!refresh_due(5100, 100, I, true, PlayState::UNKNOWN));
  CHECK(refresh_due(10, 0xFFFFE000u, I, true, PlayState::PLAYING));  // wrap
}

static void test_bands() {
  const int64_t BUF = 360 * 90;  // 25 % of 360x360
  // Small updates are drawn as they are.
  Rect small[2] = {{100, 300, 229, 303}, {250, 304, 277, 327}};
  Band b = plan_band(small, 2, 0, BUF);
  CHECK(!b.split);
  CHECK(plan_band(small, 0, 0, BUF).split == false);
  // Full screen: 90-row bands from the cursor down, wrapping to the top.
  Rect full[1] = {{0, 0, 359, 359}};
  b = plan_band(full, 1, 0, BUF);
  CHECK(b.split && b.y1 == 0 && b.y2 == 89);
  b = plan_band(full, 1, 90, BUF);
  CHECK(b.split && b.y1 == 90 && b.y2 == 179);
  b = plan_band(full, 1, 270, BUF);
  CHECK(b.split && b.y1 == 270 && b.y2 == 359);
  // Cursor below every area: start again at the top.
  Rect top[1] = {{0, 0, 359, 179}};
  b = plan_band(top, 1, 270, BUF);
  CHECK(b.split && b.y1 == 0 && b.y2 == 89);
  // Cursor inside a gap: the next area below it.
  Rect two[2] = {{0, 0, 359, 99}, {0, 200, 359, 299}};
  b = plan_band(two, 2, 120, BUF);
  CHECK(b.split && b.y1 == 200 && b.y2 == 289);
  // Narrow areas get taller bands (same pixel budget), rows stay even.
  Rect narrow[1] = {{100, 0, 249, 359}};  // 150 wide
  b = plan_band(narrow, 1, 0, BUF);
  CHECK(b.split && b.y1 == 0 && b.y2 == 215);
  // Never thinner than min_rows.
  b = plan_band(full, 1, 0, 1000, 16);
  CHECK(b.split && b.y2 - b.y1 + 1 == 16);
  // A band that covers everything is no split (overlapping areas count
  // twice in the total).
  Rect tall[2] = {{170, 0, 189, 359}, {170, 0, 189, 359}};  // 2 x 7200 px
  b = plan_band(tall, 2, 0, 8000);
  CHECK(!b.split);

  // split_rect: inside, above and below the band rows.
  Band band = {90, 179, true};
  Rect keep, def[2];
  int nd;
  CHECK(split_rect({0, 0, 359, 359}, band, &keep, def, &nd));
  CHECK(keep.y1 == 90 && keep.y2 == 179 && keep.x1 == 0 && keep.x2 == 359);
  CHECK(nd == 2 && def[0].y1 == 0 && def[0].y2 == 89 && def[1].y1 == 180 && def[1].y2 == 359);
  CHECK(split_rect({10, 100, 20, 120}, band, &keep, def, &nd));
  CHECK(nd == 0 && keep.y1 == 100 && keep.y2 == 120);
  CHECK(!split_rect({10, 200, 20, 220}, band, &keep, def, &nd));
  CHECK(nd == 1 && def[0].y1 == 200 && def[0].y2 == 220);
  CHECK(!split_rect({10, 0, 20, 40}, band, &keep, def, &nd));
  CHECK(nd == 1 && def[0].y1 == 0 && def[0].y2 == 40);

  // Full screen invalidated once: four passes cover it exactly once.
  int32_t cursor = 0;
  Rect pending[8] = {{0, 0, 359, 359}};
  int np = 1;
  int64_t drawn = 0;
  int passes = 0;
  while (np > 0 && passes < 10) {
    Band p = plan_band(pending, np, cursor, BUF);
    Rect next[8];
    int nn = 0;
    for (int i = 0; i < np; i++) {
      if (!p.split) {
        drawn += rect_px(pending[i]);
        continue;
      }
      Rect k, d[2];
      int c;
      if (split_rect(pending[i], p, &k, d, &c)) drawn += rect_px(k);
      for (int j = 0; j < c; j++) next[nn++] = d[j];
    }
    if (p.split) cursor = p.y2 + 1 >= 360 ? 0 : p.y2 + 1;
    np = nn;
    for (int i = 0; i < nn; i++) pending[i] = next[i];
    passes++;
  }
  CHECK(np == 0 && passes == 4 && drawn == 360 * 360);
}

static void test_should_sleep() {
  const uint32_t AFTER = 900000, HOLD = 3000, TIMEOUT = 60000;
  SleepIn s;
  s.screen_off = true;
  s.idle_ms = AFTER;
  CHECK(should_sleep(s, AFTER, HOLD, TIMEOUT));
  s.idle_ms = AFTER - 1;
  CHECK(!should_sleep(s, AFTER, HOLD, TIMEOUT));
  s.idle_ms = AFTER;
  // Never on USB, while playing or with the screen on
  s.usb = true;
  CHECK(!should_sleep(s, AFTER, HOLD, TIMEOUT));
  s.usb = false;
  s.playing = true;
  CHECK(!should_sleep(s, AFTER, HOLD, TIMEOUT));
  s.playing = false;
  s.screen_off = false;
  CHECK(!should_sleep(s, AFTER, HOLD, TIMEOUT));
  s.screen_off = true;
  // Check-in: wait for the report plus hold, idle time does not matter
  SleepIn c;
  c.checkin = true;
  c.screen_off = true;
  c.since_boot_ms = 8000;
  CHECK(!should_sleep(c, AFTER, HOLD, TIMEOUT));
  c.reported = true;
  c.since_report_ms = 1000;
  CHECK(!should_sleep(c, AFTER, HOLD, TIMEOUT));
  c.since_report_ms = HOLD;
  CHECK(should_sleep(c, AFTER, HOLD, TIMEOUT));
  c.playing = true;
  CHECK(!should_sleep(c, AFTER, HOLD, TIMEOUT));
  // HA unreachable: give up after the timeout
  SleepIn t;
  t.checkin = true;
  t.screen_off = true;
  t.since_boot_ms = TIMEOUT - 1;
  CHECK(!should_sleep(t, AFTER, HOLD, TIMEOUT));
  t.since_boot_ms = TIMEOUT;
  CHECK(should_sleep(t, AFTER, HOLD, TIMEOUT));
  t.usb = true;
  CHECK(!should_sleep(t, AFTER, HOLD, TIMEOUT));
  CHECK(is_playing(PlayState::PLAYING) && is_playing(PlayState::BUFFERING));
  CHECK(!is_playing(PlayState::PAUSED) && !is_playing(PlayState::UNKNOWN));
  // Long standby -> deep sleep: only on battery, 0 = never
  CHECK(!standby_to_deep(35999999, 36000, false));
  CHECK(standby_to_deep(36000000, 36000, false));
  CHECK(!standby_to_deep(36000000, 36000, true));
  CHECK(!standby_to_deep(UINT32_MAX, 0, false));
  // A stale "playing" stops counting once HA has been gone for the grace time
  CHECK(playing_now(PlayState::PLAYING, true, 0, 300000));
  CHECK(playing_now(PlayState::PLAYING, true, 999999, 300000));
  CHECK(playing_now(PlayState::PLAYING, false, 299999, 300000));
  CHECK(!playing_now(PlayState::PLAYING, false, 300000, 300000));
  CHECK(!playing_now(PlayState::PAUSED, true, 0, 300000));
}

static void test_tap_action() {
  const std::vector<std::string> src = {"Living room", "Phone"};
  CHECK(tap_action(PlayState::PLAYING, src, "Phone") == TapAction::TOGGLE);
  CHECK(tap_action(PlayState::PAUSED, src, "Phone") == TapAction::TOGGLE);
  CHECK(tap_action(PlayState::IDLE, src, "Phone") == TapAction::RESUME_ON);
  CHECK(tap_action(PlayState::OFF, src, "Phone") == TapAction::RESUME_ON);
  // Last device gone, or none known: pick one
  CHECK(tap_action(PlayState::IDLE, src, "Kitchen") == TapAction::PICK);
  CHECK(tap_action(PlayState::IDLE, src, "") == TapAction::PICK);
  // Nothing to pick from: try plain play/pause
  CHECK(tap_action(PlayState::IDLE, {}, "Phone") == TapAction::TOGGLE);
  CHECK(tap_action(PlayState::UNKNOWN, src, "Phone") == TapAction::TOGGLE);
}

static void test_sd_frame() {
  uint8_t f[6];
  sd_frame(0, 0, f);  // the well-known CMD0 and CMD8 frames
  CHECK(f[0] == 0x40 && f[4] == 0x00 && f[5] == 0x95);
  sd_frame(8, 0x1AA, f);
  CHECK(f[0] == 0x48 && f[3] == 0x01 && f[4] == 0xAA && f[5] == 0x87);
  // This board's memory chip: its CID, with the CRC it sent.
  const uint8_t cid[15] = {0x00, 0x30, 0x00, 0x41, 0x50, 0x50, 0x53, 0x44, 0x00, 0xAB, 0x00, 0x01, 0x18, 0x01, 0xA4};
  CHECK(((sd_crc7(cid, 15) << 1) | 1) == 0xF1);
}

int main() {
  test_should_sleep();
  test_tap_action();
  test_start_cause();
  test_volume_step();
  test_volume_conv();
  test_sender();
  test_state();
  test_art_url();
  test_art_scale();
  test_art_taps();
  test_art_resample();
  test_art_jobs();
  test_art_handoff();
  test_utf8();
  test_list();
  test_screen();
  test_battery();
  test_battery_view();
  test_splash_battery();
  test_time();
  test_progress();
  test_modes();
  test_browse_parse();
  test_browser();
  test_liked_songs_row();
  test_volume_feature();
  test_step_sender();
  test_art_zoom_crop();
  test_refresh();
  test_bands();
  test_sd_frame();
  if (failures) {
    std::printf("test_media_knob: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("test_media_knob: all passed\n");
  return 0;
}

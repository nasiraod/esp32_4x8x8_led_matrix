// Host-side tests for the rotary knob: the real encoder_decode.h and the real
// knobui.cpp, against a fake Display (see fake_display.cpp).
#include "display_mgr.h"
#include "otamgr.h"
#include "knobui.h"
#include "encoder_decode.h"
#include <stdio.h>
#include <string.h>
#include <vector>

extern unsigned long g_fakeNow;
namespace Display { void fakeTick(); void fakeReset(); String alertText(); }
namespace Ota { void fakeSetBusy(bool); }

static int g_checks = 0, g_fails = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fails++; \
    printf("  FAIL line %d: %s\n", __LINE__, #cond); } } while (0)
#define CHECK_STR(got, want) do { g_checks++; String _g = (got); \
    if (!(_g == want)) { g_fails++; \
    printf("  FAIL line %d: %s\n         got  \"%s\"\n         want \"%s\"\n", \
           __LINE__, #got, _g.c_str(), want); } } while (0)
#define TEST(name) static void name(); \
    struct name##_reg { name##_reg() { tests().push_back({#name, name}); } } name##_inst; \
    static void name()

struct T { const char *name; void (*fn)(); };
static std::vector<T> &tests() { static std::vector<T> v; return v; }

// ---- helpers ------------------------------------------------------------------
static void advance(unsigned long ms) {
  g_fakeNow += ms;
  Display::fakeTick();
  KnobUi::tick();
}
static void fresh() {
  g_fakeNow += 1000000;             // never let one test's timers leak into the next
  Display::fakeReset();
  Ota::fakeSetBusy(false);
  KnobUi::begin();
}
static void cw(int n = 1)  { KnobUi::rotate(n); }
static void ccw(int n = 1) { KnobUi::rotate(-n); }
static void click()        { KnobUi::click(); }
static void lng()          { KnobUi::longPress(); }
static bool inMenu()       { return !strcmp(KnobUi::stateName(), "menu"); }
static bool idle()         { return !strcmp(KnobUi::stateName(), "idle"); }

// =============================================================================
// Quadrature decode
// =============================================================================

TEST(decode_matches_the_classic_lookup_table) {
  // The well-known 16-entry table, indexed (old<<2)|new with state=(A<<1)|B.
  static const int8_t classic[16] = {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
  for (int o = 0; o < 4; o++)
    for (int n = 0; n < 4; n++)
      CHECK(encDelta((uint8_t)o, (uint8_t)n) == classic[(o << 2) | n]);
}

static int walk(const std::vector<int> &states) {
  int net = 0;
  for (size_t i = 1; i < states.size(); i++) net += encDelta((uint8_t)states[i-1], (uint8_t)states[i]);
  return net;
}

TEST(decode_clockwise_cycle_is_plus_four) {
  CHECK(walk({3, 1, 0, 2, 3}) == 4);          // CLK leads DT: the KY-040 clockwise order
}
TEST(decode_counter_clockwise_cycle_is_minus_four) {
  CHECK(walk({3, 2, 0, 1, 3}) == -4);
}
TEST(decode_contact_bounce_cancels_out) {
  CHECK(walk({3, 1, 3, 1, 3, 1, 0, 2, 3}) == 4);   // chatters on the first edge, still one cycle
  CHECK(walk({3, 2, 3, 2, 3}) == 0);               // chatter and give up
}
TEST(decode_ignores_impossible_jumps) {
  CHECK(encDelta(3, 0) == 0);                 // both lines at once: a missed edge, not a move
  CHECK(encDelta(1, 2) == 0);
  CHECK(encDelta(2, 1) == 0);
  CHECK(encDelta(0, 3) == 0);
  for (int s = 0; s < 4; s++) CHECK(encDelta((uint8_t)s, (uint8_t)s) == 0);
}

// =============================================================================
// Edges -> detents
// =============================================================================

TEST(accum_four_edges_make_one_detent) {
  EncAccum a;
  CHECK(a.feed(4, 0, 4, 400) == 1);
  CHECK(a.acc == 0);
  CHECK(a.feed(-4, 10, 4, 400) == -1);
}
TEST(accum_a_click_split_across_ticks_counts_once) {
  EncAccum a;
  CHECK(a.feed(2, 0, 4, 400) == 0);
  CHECK(a.feed(2, 5, 4, 400) == 1);
}
TEST(accum_forgets_a_half_turn_that_goes_nowhere) {
  EncAccum a;
  CHECK(a.feed(2, 0, 4, 400) == 0);
  CHECK(a.feed(0, 500, 4, 400) == 0);         // idle > 400ms: dropped
  CHECK(a.acc == 0);
  CHECK(a.feed(2, 501, 4, 400) == 0);         // so this is a fresh half, not the second half
}
TEST(accum_keeps_a_half_turn_that_resumes_in_time) {
  EncAccum a;
  CHECK(a.feed(2, 0, 4, 400) == 0);
  CHECK(a.feed(0, 300, 4, 400) == 0);
  CHECK(a.feed(2, 350, 4, 400) == 1);
}
TEST(accum_truncates_toward_zero_both_ways) {
  EncAccum a;
  CHECK(a.feed(-5, 0, 4, 400) == -1);
  CHECK(a.acc == -1);
  CHECK(a.feed(-3, 1, 4, 400) == -1);
  CHECK(a.acc == 0);
  EncAccum b;
  CHECK(b.feed(7, 0, 4, 400) == 1);
  CHECK(b.acc == 3);
}
TEST(accum_honours_steps_per_detent) {
  EncAccum two;  CHECK(two.feed(2, 0, 2, 400) == 1);
  EncAccum one;  CHECK(one.feed(3, 0, 1, 400) == 3);
}
TEST(accum_reversing_direction_cancels) {
  EncAccum a;
  CHECK(a.feed(3, 0, 4, 400) == 0);
  CHECK(a.feed(-3, 1, 4, 400) == 0);
  CHECK(a.acc == 0);
}
TEST(accum_survives_millis_wraparound) {
  EncAccum a;
  CHECK(a.feed(2, 0xFFFFFF00u, 4, 400) == 0);
  CHECK(a.feed(0, 0x00000010u, 4, 400) == 0);   // 272ms later, across the wrap: still held
  CHECK(a.acc == 2);
  CHECK(a.feed(0, 0x00000200u, 4, 400) == 0);   // ~768ms: now forgotten
  CHECK(a.acc == 0);
}

// =============================================================================
// Switch
// =============================================================================

struct Step { unsigned long at; bool level; };

// Level is `true` (released) until the first step, then follows the script.
// Returns every event, in order.
static std::vector<SwEvent> runSwitch(const std::vector<Step> &script, unsigned long end,
                                      bool startLevel = true) {
  SwDebounce sw;
  std::vector<SwEvent> out;
  bool level = startLevel;
  size_t next = 0;
  for (unsigned long t = 0; t <= end; t++) {
    while (next < script.size() && script[next].at <= t) level = script[next++].level;
    const SwEvent e = sw.update(level, t, 25, 700);
    if (e != SW_NONE) out.push_back(e);
  }
  return out;
}

TEST(switch_clean_click) {
  auto ev = runSwitch({{100, false}, {300, true}}, 1000);
  CHECK(ev.size() == 1 && ev[0] == SW_CLICK);
}
TEST(switch_click_fires_on_release_not_press) {
  auto ev = runSwitch({{100, false}}, 400);         // still held at t=400
  CHECK(ev.empty());
}
TEST(switch_bouncy_press_and_release_is_still_one_click) {
  auto ev = runSwitch({{100,false},{103,true},{106,false},{111,true},{114,false},   // chatter in
                       {400,true},{405,false},{409,true}}, 1000);                   // chatter out
  CHECK(ev.size() == 1 && ev[0] == SW_CLICK);
}
TEST(switch_ignores_a_glitch_shorter_than_the_debounce_time) {
  auto ev = runSwitch({{100, false}, {110, true}}, 1000);   // 10ms low pulse
  CHECK(ev.empty());
}
TEST(switch_long_press_fires_once_while_held_and_swallows_the_release) {
  auto ev = runSwitch({{100, false}, {1500, true}}, 2000);
  CHECK(ev.size() == 1 && ev[0] == SW_LONG);
}
TEST(switch_long_press_fires_at_the_threshold_not_at_release) {
  unsigned long firedAt = 0;
  SwDebounce sw;
  bool level = true;
  for (unsigned long t = 0; t <= 3000; t++) {
    if (t == 100) level = false;
    if (sw.update(level, t, 25, 700) == SW_LONG && !firedAt) firedAt = t;
  }
  CHECK(firedAt >= 100 + 700 && firedAt <= 100 + 25 + 700 + 2);   // while still held
}
TEST(switch_a_press_just_under_the_threshold_is_a_click) {
  auto ev = runSwitch({{100, false}, {100 + 600, true}}, 2000);
  CHECK(ev.size() == 1 && ev[0] == SW_CLICK);
}
TEST(switch_two_clicks_are_two_events) {
  auto ev = runSwitch({{100,false},{200,true},{400,false},{500,true}}, 1000);
  CHECK(ev.size() == 2 && ev[0] == SW_CLICK && ev[1] == SW_CLICK);
}
TEST(switch_held_at_boot_is_ignored_until_released) {
  // Down from t=0 (or shorted to ground): no click, and above all no long press.
  auto ev = runSwitch({}, 5000, /*startLevel=*/false);
  CHECK(ev.empty());
  // Released later, then a real click: that one counts.
  auto ev2 = runSwitch({{3000, true}, {3200, false}, {3400, true}}, 5000, false);
  CHECK(ev2.size() == 1 && ev2[0] == SW_CLICK);
}

// =============================================================================
// The interface
// =============================================================================

// --- click from the clock: the headline requirement ---------------------------

TEST(clock_click_starts_the_stopwatch_immediately) {
  fresh();
  CHECK(Display::mode() == MODE_CLOCK);
  click();
  CHECK(Display::mode() == MODE_STOPWATCH);
  CHECK(Display::swRunning());
  CHECK(idle());                                  // no menu was involved
  advance(1000);
  CHECK(Display::swElapsedMs() >= 1000 && Display::swElapsedMs() < 1100);
}
TEST(clock_click_starts_fresh_from_zero_not_from_a_stale_reading) {
  fresh();
  Display::swStart(); advance(7000); Display::swStop();
  CHECK(Display::swElapsedMs() == 7000 && !Display::swRunning());
  click();
  CHECK(Display::swRunning() && Display::swElapsedMs() < 50);
}
TEST(clock_click_never_resets_a_stopwatch_already_running) {
  fresh();
  Display::swStart(); advance(5000);               // timing something, glanced at the clock
  CHECK(Display::mode() == MODE_CLOCK);
  click();
  CHECK(Display::mode() == MODE_STOPWATCH);
  CHECK(Display::swRunning());
  CHECK(Display::swElapsedMs() >= 5000);            // 5s of timing survived
}

// --- stopwatch ----------------------------------------------------------------

TEST(stopwatch_click_toggles) {
  fresh(); click();                                 // clock -> running stopwatch
  advance(2000);
  click(); CHECK(!Display::swRunning());
  const uint32_t frozen = Display::swElapsedMs();
  advance(3000); CHECK(Display::swElapsedMs() == frozen);
  click(); CHECK(Display::swRunning());
}
TEST(stopwatch_long_press_resets_then_a_second_one_returns_to_the_clock) {
  fresh(); click(); advance(2500);
  lng();
  CHECK(Display::mode() == MODE_STOPWATCH);         // stays: it reset, did not leave
  CHECK(!Display::swRunning() && Display::swElapsedMs() == 0);
  lng();
  CHECK(Display::mode() == MODE_CLOCK);
}
TEST(stopwatch_long_press_also_resets_a_stopped_nonzero_reading) {
  fresh(); click(); advance(1500); click();         // stopped at 1.5s
  lng();
  CHECK(Display::mode() == MODE_STOPWATCH && Display::swElapsedMs() == 0);
}

// --- timer --------------------------------------------------------------------

TEST(timer_click_starts_and_stops) {
  fresh(); Display::setMode(MODE_TIMER);
  click(); CHECK(Display::timerRunning());
  advance(10000);
  click(); CHECK(!Display::timerRunning());
  CHECK(Display::timerRemainingMs() <= 290000 && Display::timerRemainingMs() > 289000);
}
TEST(timer_click_on_a_finished_timer_restarts_it_from_the_full_duration) {
  fresh(); Display::timerSet(1000); Display::setMode(MODE_TIMER);
  click(); advance(1500);
  CHECK(Display::timerFinished() && !Display::timerRunning());
  click();                                           // timerStart() alone would refuse this
  CHECK(Display::timerRunning());
  CHECK(Display::timerRemainingMs() > 900);
}
TEST(timer_long_press_resets_then_returns_to_the_clock) {
  fresh(); Display::setMode(MODE_TIMER);
  click(); advance(5000);
  lng();
  CHECK(Display::mode() == MODE_TIMER && !Display::timerRunning());
  CHECK(Display::timerRemainingMs() == Display::timerDurationMs());
  lng();
  CHECK(Display::mode() == MODE_CLOCK);
}

// --- text ---------------------------------------------------------------------

TEST(text_click_does_nothing_and_long_press_goes_home) {
  fresh(); Display::setMode(MODE_TEXT);
  click();
  CHECK(Display::mode() == MODE_TEXT && !Display::swRunning() && !Display::timerRunning());
  lng();
  CHECK(Display::mode() == MODE_CLOCK);
}
TEST(clock_long_press_does_nothing) {
  fresh(); lng();
  CHECK(Display::mode() == MODE_CLOCK && idle() && !Display::alertActive());
}

// --- menu ---------------------------------------------------------------------

TEST(turning_the_knob_opens_the_menu_and_moves_off_the_current_item) {
  fresh();
  cw();
  CHECK(inMenu());
  CHECK_STR(KnobUi::describe(), "menu:WATCH");
  CHECK(Display::alertActive());
  CHECK_STR(Display::alertText(), "WATCH");           // what the panel actually shows
}
TEST(menu_order_is_clock_watch_timer_text_bright_style_off) {
  fresh();
  const char *want[] = {"WATCH", "TIMER", "TEXT", "BRIGHT", "STYLE", "OFF", "CLOCK"};
  for (const char *w : want) { cw(); CHECK_STR(Display::alertText(), w); }
}
TEST(menu_wraps_both_ways) {
  fresh(); ccw(); CHECK_STR(Display::alertText(), "OFF");          // before CLOCK is OFF
  fresh(); cw(7); CHECK_STR(Display::alertText(), "CLOCK");        // a full lap
  fresh(); ccw(7); CHECK_STR(Display::alertText(), "CLOCK");
  fresh(); cw(8); CHECK_STR(Display::alertText(), "WATCH");
}
TEST(menu_opens_from_the_item_for_the_current_mode) {
  fresh(); Display::setMode(MODE_TIMER); cw();  CHECK_STR(Display::alertText(), "TEXT");
  fresh(); Display::setMode(MODE_TIMER); ccw(); CHECK_STR(Display::alertText(), "WATCH");
  fresh(); Display::setMode(MODE_TEXT);  cw();  CHECK_STR(Display::alertText(), "BRIGHT");
  fresh(); Display::setMode(MODE_STOPWATCH); ccw(); CHECK_STR(Display::alertText(), "CLOCK");
}
TEST(menu_selecting_a_mode_switches_to_it_and_takes_the_menu_down) {
  fresh(); cw(); click();                            // WATCH
  CHECK(Display::mode() == MODE_STOPWATCH && idle() && !Display::alertActive());
  CHECK(!Display::swRunning());                      // viewing it is not starting it

  fresh(); Display::setMode(MODE_TIMER); cw(); click();   // TEXT
  CHECK(Display::mode() == MODE_TEXT && idle() && !Display::alertActive());

  fresh(); Display::setMode(MODE_TEXT); ccw(2); click();  // text(3) -2 -> WATCH(1)... then CLOCK below
  CHECK(Display::mode() == MODE_STOPWATCH);
  fresh(); Display::setMode(MODE_TEXT); ccw(3); click();  // -> CLOCK
  CHECK(Display::mode() == MODE_CLOCK && idle());
}
TEST(menu_does_nothing_until_you_select) {
  fresh(); cw(3);
  CHECK(Display::mode() == MODE_CLOCK);
}
TEST(menu_times_out_with_no_change) {
  fresh(); cw();
  advance(4900); CHECK(inMenu() && Display::alertActive());
  advance(200);  CHECK(idle() && !Display::alertActive());
  CHECK(Display::mode() == MODE_CLOCK);
}
TEST(menu_every_input_restarts_the_timeout) {
  fresh(); cw();
  advance(3000); cw();
  advance(3000); CHECK(inMenu());                    // 3s since the last turn, not 6
  advance(2100); CHECK(idle());
}
TEST(menu_long_press_cancels) {
  fresh(); cw(2); lng();
  CHECK(idle() && !Display::alertActive() && Display::mode() == MODE_CLOCK);
}
TEST(menu_overlay_outlives_the_timeout_so_tick_always_decides) {
  fresh(); cw();
  advance(4999);
  CHECK(Display::alertActive());                     // never expires out from under us
}

// --- off / wake ---------------------------------------------------------------

TEST(menu_off_blanks_the_panel) {
  fresh(); ccw();  CHECK_STR(Display::alertText(), "OFF");
  click();
  CHECK(!Display::screen() && idle() && !Display::alertActive());
}
TEST(first_input_on_a_blank_panel_only_wakes_it) {
  fresh(); Display::setScreen(false);
  click();                                           // would start the stopwatch if it counted
  CHECK(Display::screen());
  CHECK(Display::mode() == MODE_CLOCK && !Display::swRunning());
  click();                                           // now it counts
  CHECK(Display::mode() == MODE_STOPWATCH && Display::swRunning());
}
TEST(turning_a_blank_panel_wakes_it_without_opening_a_menu) {
  fresh(); Display::setScreen(false);
  cw();
  CHECK(Display::screen() && idle() && !Display::alertActive());
}
TEST(long_press_on_a_blank_panel_only_wakes_it) {
  fresh(); Display::setMode(MODE_STOPWATCH); Display::swStart(); advance(1000);
  Display::setScreen(false);
  lng();
  CHECK(Display::screen() && Display::swRunning());  // did not reset
}

// --- brightness ---------------------------------------------------------------

static void enterBright() { fresh(); cw(4); click(); }   // CLOCK -> ... -> BRIGHT

TEST(bright_adjuster_shows_the_level_with_a_sun) {
  enterBright();
  CHECK_STR(KnobUi::stateName(), "bright");
  CHECK_STR(Display::alertText(), "{sun}5");
  cw(3);  CHECK(Display::intensity() == 8);   CHECK_STR(Display::alertText(), "{sun}8");
  ccw(5); CHECK(Display::intensity() == 3);   CHECK_STR(Display::alertText(), "{sun}3");
}
TEST(bright_applies_live_and_clamps_at_both_ends) {
  enterBright();
  cw(40);  CHECK(Display::intensity() == 15);
  ccw(40); CHECK(Display::intensity() == 0);
  cw(1);   CHECK(Display::intensity() == 1);
}
TEST(bright_click_keeps_the_value_and_closes) {
  enterBright(); cw(4); click();
  CHECK(idle() && !Display::alertActive() && Display::intensity() == 9);
}
TEST(bright_timeout_keeps_the_value) {
  enterBright(); cw(2);
  advance(5100);
  CHECK(idle() && !Display::alertActive() && Display::intensity() == 7);
}
TEST(bright_long_press_undoes_it) {
  enterBright(); cw(6); CHECK(Display::intensity() == 11);
  lng();
  CHECK(idle() && Display::intensity() == 5 && !Display::alertActive());
}

TEST(bright_long_press_during_a_dimmed_sleep_window_keeps_the_users_level) {
  fresh(); Display::setDimOverride(1);                   // sleep window dimming over level 5
  cw(4); click();                                        // into BRIGHT
  CHECK_STR(Display::alertText(), "{sun}1");             // shows what the panel is at
  cw(3); CHECK(Display::intensity() == 4);
  lng();
  CHECK(Display::userIntensity() == 5);                  // NOT overwritten by the dim level
  CHECK(Display::dimOverride() == 1 && Display::intensity() == 1);
}

// --- clock style --------------------------------------------------------------

static void enterStyle() { fresh(); cw(5); click(); }

TEST(style_adjuster_previews_on_the_clock_itself_with_no_overlay) {
  enterStyle();
  CHECK_STR(KnobUi::stateName(), "style");
  CHECK(Display::mode() == MODE_CLOCK);
  CHECK(!Display::alertActive());                    // the clock is the preview
}
TEST(style_cycles_through_the_five_styles_and_wraps) {
  enterStyle();                                      // starts at hmsbig (the last)
  CHECK(Display::clockStyle() == CLK_HMS_BIG);
  cw(); CHECK(Display::clockStyle() == CLK_HM_BAR);  // wraps
  cw(); CHECK(Display::clockStyle() == CLK_HM_BLINK);
  cw(); CHECK(Display::clockStyle() == CLK_MS);
  cw(); CHECK(Display::clockStyle() == CLK_HMS);
  cw(); CHECK(Display::clockStyle() == CLK_HMS_BIG);
  ccw(); CHECK(Display::clockStyle() == CLK_HMS);
}
TEST(style_never_lands_on_custom_which_needs_a_format_string) {
  enterStyle();
  for (int i = 0; i < 12; i++) { cw(); CHECK(Display::clockStyle() != CLK_CUSTOM); }
}
TEST(style_from_a_custom_clock_enters_the_list) {
  fresh(); Display::setClockStyle(CLK_CUSTOM); cw(5); click();
  cw(); CHECK(Display::clockStyle() == CLK_HM_BAR);
  fresh(); Display::setClockStyle(CLK_CUSTOM); cw(5); click();
  ccw(); CHECK(Display::clockStyle() == CLK_HMS);
}
TEST(style_click_and_timeout_keep_it) {
  enterStyle(); cw(2); click();
  CHECK(idle() && Display::clockStyle() == CLK_HM_BLINK);
  enterStyle(); cw(3);
  advance(5100);
  CHECK(idle() && Display::clockStyle() == CLK_MS && Display::mode() == MODE_CLOCK);
}
TEST(style_long_press_restores_both_the_style_and_the_mode_it_came_from) {
  fresh(); Display::setMode(MODE_TEXT); Display::setClockStyle(CLK_MS);
  cw(2);                                             // text(3) +2 -> STYLE(5)
  CHECK_STR(Display::alertText(), "STYLE");
  click();
  CHECK(Display::mode() == MODE_CLOCK);              // had to switch to show a preview
  cw(2);
  CHECK(Display::clockStyle() != CLK_MS);
  lng();
  CHECK(idle() && Display::clockStyle() == CLK_MS && Display::mode() == MODE_TEXT);
}

// --- timer duration -----------------------------------------------------------

static void enterTimerSet() { fresh(); cw(2); click(); }   // CLOCK -> TIMER

TEST(timer_adjuster_opens_on_the_real_duration) {
  enterTimerSet();
  CHECK_STR(KnobUi::stateName(), "timer");
  CHECK_STR(Display::alertText(), "{hourglass}05:00");
}
TEST(timer_adjuster_clicking_straight_away_changes_nothing) {
  enterTimerSet();
  click();
  CHECK(idle() && Display::mode() == MODE_TIMER);
  CHECK(Display::timerDurationMs() == 300000 && !Display::timerRunning());
}
TEST(timer_adjuster_steps_up_and_sets_the_duration_stopped) {
  enterTimerSet();
  cw();  CHECK_STR(Display::alertText(), "{hourglass}06:00");
  cw(4); CHECK_STR(Display::alertText(), "{hourglass}10:00");
  cw();  CHECK_STR(Display::alertText(), "{hourglass}12:00");   // steps widen
  cw();  CHECK_STR(Display::alertText(), "{hourglass}15:00");
  click();
  CHECK(idle() && Display::mode() == MODE_TIMER);
  CHECK(Display::timerDurationMs() == 15 * 60000UL);
  CHECK(Display::timerRemainingMs() == 15 * 60000UL && !Display::timerRunning());
  click();                                                      // and one more click runs it
  CHECK(Display::timerRunning());
}
TEST(timer_adjuster_steps_down) {
  enterTimerSet();
  ccw(3); CHECK_STR(Display::alertText(), "{hourglass}02:00");
}
TEST(timer_adjuster_clamps_at_one_and_ninety_minutes) {
  enterTimerSet(); ccw(50); CHECK_STR(Display::alertText(), "{hourglass}01:00");
  cw(50);                   CHECK_STR(Display::alertText(), "{hourglass}90:00");
  click();                  CHECK(Display::timerDurationMs() == 90 * 60000UL);
}
TEST(timer_adjuster_off_the_steps_shows_the_truth_then_lands_beside_it) {
  fresh(); Display::timerSet(90000);                 // 1m30s is not a step
  cw(2); click();
  CHECK_STR(Display::alertText(), "{hourglass}01:30");        // honest about what it is
  cw();  CHECK_STR(Display::alertText(), "{hourglass}02:00"); // next step ABOVE 1:30

  fresh(); Display::timerSet(90000);
  cw(2); click();
  ccw(); CHECK_STR(Display::alertText(), "{hourglass}01:00"); // next step BELOW, not 2 clicks away
}
TEST(timer_adjuster_opening_and_clicking_leaves_an_off_step_duration_alone) {
  fresh(); Display::timerSet(90000);
  cw(2); click(); click();
  CHECK(Display::timerDurationMs() == 90000 && Display::mode() == MODE_TIMER);
}
TEST(timer_adjuster_timeout_applies_what_was_dialled) {
  enterTimerSet(); cw(2);
  advance(5100);
  CHECK(idle() && Display::timerDurationMs() == 7 * 60000UL && Display::mode() == MODE_TIMER);
}
TEST(timer_adjuster_long_press_cancels_without_touching_the_timer) {
  enterTimerSet(); cw(5);
  lng();
  CHECK(idle() && Display::timerDurationMs() == 300000 && Display::mode() == MODE_CLOCK);
}

// --- robustness ---------------------------------------------------------------

TEST(something_else_taking_the_display_drops_the_menu) {
  fresh(); cw(2);
  CHECK(inMenu());
  Display::setMode(MODE_TEXT);                       // e.g. a `text` command: cancels the alert
  advance(10);
  CHECK(idle());
}
TEST(nothing_is_accepted_while_an_ota_is_being_written) {
  fresh(); Ota::fakeSetBusy(true);
  cw(); click(); lng();
  CHECK(idle() && Display::mode() == MODE_CLOCK && !Display::alertActive() && !Display::swRunning());
  Ota::fakeSetBusy(false);
  cw(); CHECK(inMenu());
}
TEST(zero_detents_is_a_no_op) {
  fresh(); cw(0);
  CHECK(idle() && !Display::alertActive());
}
TEST(describe_has_no_spaces_so_it_is_safe_in_key_value_status_lines) {
  fresh();
  CHECK(strchr(KnobUi::describe().c_str(), ' ') == nullptr);
  cw(); CHECK(strchr(KnobUi::describe().c_str(), ' ') == nullptr);
  click(); cw(); /* now in TIMER?  */
  enterBright(); CHECK(strchr(KnobUi::describe().c_str(), ' ') == nullptr);
  enterStyle();  CHECK(strchr(KnobUi::describe().c_str(), ' ') == nullptr);
  enterTimerSet(); CHECK(strchr(KnobUi::describe().c_str(), ' ') == nullptr);
}

// =============================================================================

int main() {
  int failedTests = 0;
  for (const T &t : tests()) {
    const int before = g_fails;
    t.fn();
    const bool ok = (g_fails == before);
    printf("%s %s\n", ok ? "ok  " : "FAIL", t.name);
    if (!ok) failedTests++;
  }
  printf("\n%d tests, %d checks, %d failed tests, %d failed checks\n",
         (int)tests().size(), g_checks, failedTests, g_fails);
  return g_fails ? 1 : 0;
}

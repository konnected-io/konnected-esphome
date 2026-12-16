// Host-side tests for what GDODoor::set_state() publishes.
//
// The real components/secplus_gdo/cover/gdo_door.cpp is compiled against stub
// ESPHome and gdolib headers (stubs/) and fed the door events gdolib would
// send. Each publish_state() is recorded: that is what the native API, MQTT and
// the web server's /events stream see. The Makefile builds and runs this twice,
// with and without USE_MQTT, because the cover skips some publishes when an
// mqtt: component is present (the Konnected cloud package has one).
//
// Two rules are checked in both builds:
//   - every change of door state is published (issue #157), and
//   - with MQTT, position-only updates while the door travels are not (the
//     original reason for the USE_MQTT guard: don't flood the broker).

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "fake_gdo.h"
#include "gdo_door.h"

using namespace esphome;
using namespace esphome::cover;
using esphome::secplus_gdo::GDODoor;

#ifdef USE_MQTT
static const bool MQTT = true;
#else
static const bool MQTT = false;
#endif

// ---------------------------------------------------------------------------
// Minimal test runner

struct TestCase {
  const char *name;
  std::function<void()> fn;
};
static std::vector<TestCase> &tests() {
  static std::vector<TestCase> t;
  return t;
}
struct Register {
  Register(const char *name, std::function<void()> fn) { tests().push_back({name, std::move(fn)}); }
};
#define TEST(name) \
  static void name(); \
  static Register reg_##name(#name, name); \
  static void name()

static int g_failures = 0;
static std::vector<std::string> g_messages;

#define CHECK(cond, ...) \
  do { \
    if (!(cond)) { \
      char buf_[256]; \
      snprintf(buf_, sizeof(buf_), __VA_ARGS__); \
      g_messages.push_back(std::string(__FILE__ ":") + std::to_string(__LINE__) + ": " + buf_); \
      g_failures++; \
    } \
  } while (0)

// ---------------------------------------------------------------------------
// Fixture

// Exposes the protected entry points a test drives directly.
class TestDoor : public GDODoor {
 public:
  using GDODoor::check_close_started;
  using GDODoor::control;

  TestDoor() {
    fake_gdo::reset();
    this->set_sync_state(true);
  }

  // A door event as gdolib delivers it (position: 1.0 open .. 0.0 closed).
  void event(gdo_door_state_t s, float pos) { this->set_state(s, pos); }

  // Bring the door to a settled state and forget what that published.
  void settle(gdo_door_state_t s, float pos) {
    this->event(s, pos);
    this->published.clear();
  }

  // Travel from `from` to `to` in steps, as gdolib's 500ms position timer does.
  void travel(gdo_door_state_t moving, float from, float to, int steps) {
    for (int i = 0; i < steps; i++) {
      this->event(moving, from + (to - from) * i / steps);
    }
  }

  const Published &last() const { return this->published.back(); }
};

static bool near(float a, float b) { return std::fabs(a - b) < 0.001f; }

static const char *op_name(CoverOperation op) {
  switch (op) {
    case COVER_OPERATION_OPENING: return "OPENING";
    case COVER_OPERATION_CLOSING: return "CLOSING";
    default: return "IDLE";
  }
}

// The last thing published is a settled door at `pos`.
static void check_published_settled(const TestDoor &d, float pos, const char *what) {
  CHECK(!d.published.empty(), "%s: nothing was published; clients still show the previous state", what);
  if (d.published.empty())
    return;
  CHECK(near(d.last().position, pos), "%s: last published position %.2f, expected %.2f", what, d.last().position,
        pos);
  CHECK(d.last().operation == COVER_OPERATION_IDLE, "%s: last published operation %s, expected IDLE", what,
        op_name(d.last().operation));
}

// ---------------------------------------------------------------------------
// Issue #157: a change of door state must always be published

// The Cover starts at COVER_OPEN. After a reboot with the door closed, gdolib's
// first door event is CLOSED; if it isn't published, every client that
// connected before sync shows Open until the door next moves.
TEST(boot_with_door_closed_publishes_closed) {
  TestDoor d;
  d.event(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
  check_published_settled(d, COVER_CLOSED, "first CLOSED after boot");
}

// The catch-up path (GDOComponent::republish_status_) re-sends the door state
// after dropped events. It must also get CLOSED out after boot.
TEST(boot_closed_then_republish_still_publishes_closed) {
  TestDoor d;
  d.event(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
  d.event(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);  // republish_status_()
  check_published_settled(d, COVER_CLOSED, "CLOSED after boot and a republish");
}

// gdolib reports a state change even if the intermediate OPENING/CLOSING never
// arrived (lost on the wire, or a short Sec+1.0 poll gap).
TEST(open_to_closed_without_closing_event_publishes_closed) {
  TestDoor d;
  d.settle(GDO_DOOR_STATE_OPEN, COVER_OPEN);
  d.event(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
  check_published_settled(d, COVER_CLOSED, "OPEN -> CLOSED");
}

TEST(closed_to_open_without_opening_event_publishes_open) {
  TestDoor d;
  d.settle(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
  d.event(GDO_DOOR_STATE_OPEN, COVER_OPEN);
  check_published_settled(d, COVER_OPEN, "CLOSED -> OPEN");
}

TEST(stopped_to_closed_without_closing_event_publishes_closed) {
  TestDoor d;
  d.settle(GDO_DOOR_STATE_OPEN, COVER_OPEN);
  d.event(GDO_DOOR_STATE_CLOSING, 0.9f);
  d.event(GDO_DOOR_STATE_STOPPED, 0.5f);
  d.published.clear();
  d.event(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
  check_published_settled(d, COVER_CLOSED, "STOPPED -> CLOSED");
}

// ---------------------------------------------------------------------------
// What must keep working: dedupe, travel throttling under MQTT, normal cycles

TEST(repeated_identical_state_is_not_republished) {
  TestDoor d;
  d.settle(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
  for (int i = 0; i < 3; i++)
    d.event(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
  CHECK(d.published.empty(), "identical CLOSED events published %zu times, expected 0", d.published.size());
}

// A full close: gdolib sends CLOSING, then a position update every 500ms, then
// CLOSED. With MQTT only the two operation changes go out; without it, every
// update does (local clients get a moving position bar).
TEST(full_close_publishes_operation_changes_only_with_mqtt) {
  TestDoor d;
  d.settle(GDO_DOOR_STATE_OPEN, COVER_OPEN);
  const int steps = 20;
  d.travel(GDO_DOOR_STATE_CLOSING, 0.99f, 0.01f, steps);
  d.event(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);

  const size_t expected = MQTT ? 2 : steps + 1;
  CHECK(d.published.size() == expected, "full close published %zu times, expected %zu", d.published.size(),
        expected);
  CHECK(!d.published.empty() && d.published.front().operation == COVER_OPERATION_CLOSING,
        "first publish of a close is not CLOSING");
  check_published_settled(d, COVER_CLOSED, "end of full close");
}

TEST(full_open_publishes_operation_changes_only_with_mqtt) {
  TestDoor d;
  d.settle(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
  const int steps = 20;
  d.travel(GDO_DOOR_STATE_OPENING, 0.01f, 0.99f, steps);
  d.event(GDO_DOOR_STATE_OPEN, COVER_OPEN);

  const size_t expected = MQTT ? 2 : steps + 1;
  CHECK(d.published.size() == expected, "full open published %zu times, expected %zu", d.published.size(),
        expected);
  CHECK(!d.published.empty() && d.published.front().operation == COVER_OPERATION_OPENING,
        "first publish of an open is not OPENING");
  check_published_settled(d, COVER_OPEN, "end of full open");
}

TEST(partial_move_publishes_stopped_position) {
  TestDoor d;
  d.settle(GDO_DOOR_STATE_OPEN, COVER_OPEN);
  d.travel(GDO_DOOR_STATE_CLOSING, 0.95f, 0.45f, 10);
  d.event(GDO_DOOR_STATE_STOPPED, 0.4f);
  check_published_settled(d, 0.4f, "partial close");
}

// Close command from HA/app: optimistic CLOSING, pre-close warning, close sent,
// then the opener refuses (e.g. beam blocked) and never reports motion. The
// close watchdog must put the cover back to OPEN.
TEST(refused_close_is_reverted_to_open) {
  TestDoor d;
  d.settle(GDO_DOOR_STATE_OPEN, COVER_OPEN);
  d.control(CoverCall().set_command_close());
  CHECK(!d.published.empty() && d.last().operation == COVER_OPERATION_CLOSING,
        "close command did not publish an optimistic CLOSING");
  CHECK(d.fire_timeout("pre_close"), "no pre-close warning scheduled");
  CHECK(fake_gdo::sent.close == 1, "close sent %d times, expected 1", fake_gdo::sent.close);

  fake_gdo::status.door = GDO_DOOR_STATE_OPEN;
  fake_gdo::status.door_position = 0;
  CHECK(d.fire_timeout("close_watchdog"), "no close watchdog scheduled");
  check_published_settled(d, COVER_OPEN, "refused close");
}

// The close watchdog can't tell a refused close from one whose CLOSING update
// was lost (issue #157, follow-up comment): it reverts to OPEN while the door
// is actually coming down. The CLOSED that follows must still get out, or the
// cover reads Open on a closed door until it next moves.
TEST(closed_after_false_watchdog_revert_is_published) {
  TestDoor d;
  d.settle(GDO_DOOR_STATE_OPEN, COVER_OPEN);
  d.control(CoverCall().set_command_close());
  d.fire_timeout("pre_close");
  fake_gdo::status.door = GDO_DOOR_STATE_OPEN;  // CLOSING never reached gdolib
  fake_gdo::status.door_position = 0;
  d.fire_timeout("close_watchdog");
  d.published.clear();

  d.event(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
  check_published_settled(d, COVER_CLOSED, "CLOSED after the watchdog reverted to OPEN");
}

// ---------------------------------------------------------------------------
// Issue #166: the close watchdog must not revert a close that really started.
//
// When the opener's CLOSING update is lost, gdolib's door state stays OPEN
// while the door comes down, the same as for a close the opener refused. The
// watchdog has to wait until a moving door would have reported CLOSED, or see
// the opener's motor running, before it decides the close was refused.

// gdolib with the door open and idle. close_ms is gdolib's measured full-close
// time, 0 until a close has been measured.
static void opener_open(uint16_t close_ms) {
  fake_gdo::status = {GDO_DOOR_STATE_OPEN, GDO_MOTOR_STATE_OFF, close_ms, 0};
}

// A close from Home Assistant or the app: control(), then the pre-close
// warning runs out and the close goes to the opener.
static void close_from_app(TestDoor &d) {
  d.settle(GDO_DOOR_STATE_OPEN, COVER_OPEN);
  d.control(CoverCall().set_command_close());
  CHECK(d.fire_timeout("pre_close"), "no pre-close warning scheduled");
  CHECK(fake_gdo::sent.close == 1, "close sent %d times, expected 1", fake_gdo::sent.close);
}

// The door arrives closed: gdolib's status and the event it delivers.
static void door_reaches_closed(TestDoor &d) {
  fake_gdo::status.door = GDO_DOOR_STATE_CLOSED;
  fake_gdo::status.door_position = 10000;
  fake_gdo::status.motor = GDO_MOTOR_STATE_OFF;
  d.event(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
}

// Whether the watchdog put the cover back to Open after the close was sent.
static bool reverted_to_open(const TestDoor &d) {
  for (auto &p : d.published) {
    if (p.operation == COVER_OPERATION_IDLE && near(p.position, COVER_OPEN))
      return true;
  }
  return false;
}

// A close whose CLOSING update (and, on Security+ 2.0, motor frame) is lost, on
// the bench door: gdolib measures its close at 11854ms, and CLOSED arrives 13.0s
// after the close is sent. The cover must stay on CLOSING until then, whatever
// gdolib knows of the close time.
static void check_lost_closing_not_reverted(uint16_t close_ms, const char *what) {
  TestDoor d;
  opener_open(close_ms);
  close_from_app(d);
  d.run_for(13000);  // door travelling, gdolib still says OPEN
  CHECK(!reverted_to_open(d), "%s: cover reverted to Open while the door was closing", what);
  door_reaches_closed(d);
  d.run_for(60000);
  CHECK(!reverted_to_open(d), "%s: cover read Open at some point during a close that succeeded", what);
  check_published_settled(d, COVER_CLOSED, what);
}

// The case from the issue. The old fixed 10s watchdog reverted to Open 3s
// before the door reached CLOSED.
TEST(lost_closing_update_is_not_reverted) {
  check_lost_closing_not_reverted(11854, "close time measured");
}

// gdolib measures the close time once and keeps it, so it can be short of the
// real one: the bench unit had 5587ms stored for a 12s door.
TEST(lost_closing_update_is_not_reverted_with_a_stale_close_time) {
  check_lost_closing_not_reverted(5587, "close time stale (5.6s for a 12s door)");
}

// Before gdolib has measured a close: new install, or "Reset door timings".
TEST(lost_closing_update_is_not_reverted_before_close_time_is_measured) {
  check_lost_closing_not_reverted(0, "close time not measured yet");
}

// A refused close is still reverted, once a door that moved would have
// finished: not before the measured close time, and not long after it.
TEST(refused_close_is_reverted_after_measured_close_time) {
  TestDoor d;
  opener_open(20000);
  close_from_app(d);
  d.run_for(20000);
  CHECK(!reverted_to_open(d), "refused close reverted before the measured close time (20s) ran out");
  CHECK(!d.published.empty() && d.last().operation == COVER_OPERATION_CLOSING,
        "cover is not on the optimistic CLOSING while waiting");
  d.run_for(10000);
  check_published_settled(d, COVER_OPEN, "refused close, 30s after it was sent");
}

// With no close time to go on, a refused close is reverted 15s after it was sent.
TEST(refused_close_without_measured_close_time_is_reverted_at_15s) {
  TestDoor d;
  opener_open(0);
  close_from_app(d);
  d.run_for(15000);
  check_published_settled(d, COVER_OPEN, "refused close, close time unknown, 15s after it was sent");
}

// Security+ 2.0 sends a motor frame when the motor starts, separate from the
// door state. If it got through, the close started, whatever the door state
// says: here a 25s door with a stale 5.6s close time, so the watchdog fires
// mid-travel.
TEST(close_with_motor_on_is_not_reverted) {
  TestDoor d;
  opener_open(5587);
  close_from_app(d);
  fake_gdo::status.motor = GDO_MOTOR_STATE_ON;  // CLOSING lost, motor frame arrived
  d.run_for(24000);
  CHECK(!reverted_to_open(d), "cover reverted to Open while gdolib reported the motor running");
  door_reaches_closed(d);
  d.run_for(60000);
  check_published_settled(d, COVER_CLOSED, "close with motor on and a missed CLOSING update");
}

// When the CLOSING update arrives, as it normally does, the watchdog has nothing
// to do.
TEST(normal_close_from_app_ends_closed) {
  TestDoor d;
  opener_open(13000);
  close_from_app(d);
  fake_gdo::status.door = GDO_DOOR_STATE_CLOSING;
  fake_gdo::status.motor = GDO_MOTOR_STATE_ON;
  d.travel(GDO_DOOR_STATE_CLOSING, 0.99f, 0.01f, 10);
  d.run_for(5000);
  door_reaches_closed(d);
  d.run_for(60000);
  CHECK(!reverted_to_open(d), "a normal close read Open at some point");
  check_published_settled(d, COVER_CLOSED, "normal close from the app");
}

// ---------------------------------------------------------------------------

int main() {
  printf("secplus_gdo cover tests, USE_MQTT %s\n", MQTT ? "defined" : "not defined");
  int failed_tests = 0;
  for (auto &t : tests()) {
    int before = g_failures;
    g_messages.clear();
    t.fn();
    bool ok = g_failures == before;
    printf("  %s  %s\n", ok ? "PASS" : "FAIL", t.name);
    for (auto &m : g_messages)
      printf("        %s\n", m.c_str());
    if (!ok)
      failed_tests++;
  }
  printf("%d/%zu passed\n", (int) tests().size() - failed_tests, tests().size());
  return failed_tests ? 1 : 0;
}

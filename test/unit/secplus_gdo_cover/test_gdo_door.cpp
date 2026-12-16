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

  fake_gdo::status = {GDO_DOOR_STATE_OPEN, 0};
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
  fake_gdo::status = {GDO_DOOR_STATE_OPEN, 0};  // CLOSING never reached gdolib
  d.fire_timeout("close_watchdog");
  d.published.clear();

  d.event(GDO_DOOR_STATE_CLOSED, COVER_CLOSED);
  check_published_settled(d, COVER_CLOSED, "CLOSED after the watchdog reverted to OPEN");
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

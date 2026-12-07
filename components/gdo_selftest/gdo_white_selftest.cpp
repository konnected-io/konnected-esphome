#include "gdo_white_selftest.h"

#ifdef USE_SENSOR

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>

#include "esphome/core/log.h"

namespace esphome {
namespace gdo_selftest {

static const char *const TAG = "ktest";

// Let USB enumerate and the host attach before the first prompt.
static const uint32_t START_DELAY_MS = 1500;
// Re-prompt (tone) this often while waiting for the box or the block.
static const uint32_t PROMPT_REPEAT_MS = 10000;
// Range readings judged together. At the 200ms update_interval the YAML sets
// on the sensor, that's 1.6s of steady readings.
static const size_t RANGE_WINDOW = 8;
// Until a "closed" check has passed, IN must hold closed this long to count,
// so a block that is still landing doesn't pass a check on a bounce.
static const uint32_t CONTACT_STABLE_MS = 300;
// Each check waits up to STEP_TIMEOUT_MS for IN to hold the expected level
// for STEP_STABLE_MS. The timeout covers relay operate/bounce times and any
// output capacitance on STR; the stability window rides out a momentary slip.
static const uint32_t STEP_STABLE_MS = 100;
static const uint32_t STEP_TIMEOUT_MS = 1500;

struct Step {
  const char *name;
  bool relay;
  bool str;
  bool want_open;
  const char *hint;  // likely causes when the check fails
};

// One output at a time, never both. "closed" checks prove the block is
// touching (a slipped block reads open); each "open" check follows one. The
// first check also waits (contact_timeout) for the block to land.
static const Step STEPS[] = {
    {"relay_close", true, false, false, "relay didn't close: relay, its driver or the DOOR contacts"},
    {"relay_open", false, false, true, "relay stuck closed, or input shorted"},
    {"str_on", false, true, false, "STR output didn't switch on"},
    {"str_off", false, false, true, "STR output stuck on"},
};
static const size_t STEP_COUNT = sizeof(STEPS) / sizeof(STEPS[0]);

void GDOWhiteSelfTest::setup() {
  this->input_pin_->setup();
  this->relay_pin_->setup();
  this->str_pin_->setup();
  this->set_outputs_(false, false);
  this->range_window_.reserve(RANGE_WINDOW + 1);
  this->range_sensor_->add_on_state_callback([this](float state) { this->on_range_(state); });

  this->state_ = State::WAIT_START;
  this->state_started_ = millis();
  this->test_started_ = this->state_started_;
}

void GDOWhiteSelfTest::dump_config() {
  ESP_LOGCONFIG(TAG,
                "GDO White self-test:\n"
                "  Range: %d mm +/- %d mm, spread <= %d mm, timeout %" PRIu32 " ms\n"
                "  Min RSSI: %d dBm\n"
                "  Contact timeout: %" PRIu32 " ms\n"
                "  Max attempts: %u",
                this->range_expected_mm_, this->range_tolerance_mm_, this->range_max_spread_mm_, this->range_timeout_,
                this->min_rssi_, this->contact_timeout_, this->max_attempts_);
  LOG_PIN("  Input pin: ", this->input_pin_);
  LOG_PIN("  Relay pin: ", this->relay_pin_);
  LOG_PIN("  STR pin: ", this->str_pin_);
}

void GDOWhiteSelfTest::loop() {
  const uint32_t now = millis();
  const uint32_t in_state = now - this->state_started_;

  switch (this->state_) {
    case State::WAIT_START:
      if (in_state < START_DELAY_MS)
        return;
      ESP_LOGI(TAG, "Starting self-test");
      this->state_ = State::RANGE_WAIT;
      this->state_started_ = now;
      this->last_prompt_ = now;
      this->range_window_.clear();
      this->status_("waiting for harness: place the unit under the range box");
      this->target_waiting_callbacks_.call();
      return;

    case State::RANGE_WAIT:
      if (this->range_component_->is_failed()) {
        this->add_("range_sensor", Verdict::FAIL, "VL53L0X not responding on I2C (sensor setup failed)");
        this->finish_range_(now, false);
        return;
      }
      if (this->range_locked_) {
        char detail[96];
        this->range_stats_(detail, sizeof(detail));
        this->add_("range_sensor", Verdict::PASS, detail);
        this->finish_range_(now, true);
        return;
      }
      if (in_state >= this->range_timeout_) {
        char stats[96];
        char detail[192];
        if (this->range_valid_ == 0) {
          snprintf(detail, sizeof(detail),
                   "no readings in %" PRIu32 "s, %" PRIu32 " out of range (box not placed, or sensor / lens fault)",
                   this->range_timeout_ / 1000, this->range_invalid_);
        } else {
          this->range_stats_(stats, sizeof(stats));
          snprintf(detail, sizeof(detail), "never steady: last %s (box placement, or sensor / lens fault)", stats);
        }
        this->add_("range_sensor", Verdict::FAIL, detail);
        this->finish_range_(now, false);
        return;
      }
      if (now - this->last_prompt_ >= PROMPT_REPEAT_MS) {
        this->last_prompt_ = now;
        this->target_waiting_callbacks_.call();
      }
      return;

    case State::STEP: {
      const Step &step = STEPS[this->step_index_];
      // Before any "closed" check has passed, the block may still be landing.
      const bool awaiting_contact = !step.want_open && !this->contact_;
      const uint32_t stable_ms = awaiting_contact ? CONTACT_STABLE_MS : STEP_STABLE_MS;

      if (!this->burst_matches_(step.want_open)) {
        this->stable_since_ = 0;
      } else if (this->stable_since_ == 0) {
        this->stable_since_ = now ? now : 1;
      }

      if (this->stable_since_ != 0 && now - this->stable_since_ >= stable_ms) {
        this->finish_step_(now, true);
      } else if (in_state >= this->step_timeout_()) {
        this->finish_step_(now, false);
      } else if (awaiting_contact && now - this->last_prompt_ >= PROMPT_REPEAT_MS) {
        this->last_prompt_ = now;
        this->waiting_callbacks_.call(this->attempt_);
      }
      return;
    }

    case State::WIFI_WAIT:
      if (!this->wifi_ready_(now))
        return;
      this->finish_(now);
      this->state_ = State::DONE;
      this->state_started_ = now;
      return;

    case State::DONE:
      this->loop_report_(now);
      return;
  }
}

// ---- Range --------------------------------------------------------------

void GDOWhiteSelfTest::on_range_(float meters) {
  if (this->state_ != State::RANGE_WAIT || this->range_locked_)
    return;
  float mm = std::isnan(meters) ? NAN : meters * 1000.0f;
  if (std::isnan(mm)) {
    this->range_invalid_++;
  } else {
    this->range_valid_++;
  }
  this->range_window_.push_back(mm);
  if (this->range_window_.size() > RANGE_WINDOW)
    this->range_window_.erase(this->range_window_.begin());
  this->range_locked_ = this->range_window_ok_();
}

// A full window of real readings, centred on the expected distance and
// consistent with each other.
bool GDOWhiteSelfTest::range_window_ok_() const {
  if (this->range_window_.size() < RANGE_WINDOW)
    return false;
  std::vector<float> v(this->range_window_);
  for (float mm : v) {
    if (std::isnan(mm))
      return false;
  }
  std::sort(v.begin(), v.end());
  float median = (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2.0f;
  return std::fabs(median - (float) this->range_expected_mm_) <= (float) this->range_tolerance_mm_ &&
         v.back() - v.front() <= (float) this->range_max_spread_mm_;
}

// "median=140 min=137 max=141 n=8/8 want=140+/-5 spread<=5" (mm), over the
// readings in the window (n = how many were real readings).
void GDOWhiteSelfTest::range_stats_(char *buf, size_t len) const {
  std::vector<float> v;
  for (float mm : this->range_window_) {
    if (!std::isnan(mm))
      v.push_back(mm);
  }
  if (v.empty()) {
    snprintf(buf, len, "n=0/%u want=%d+/-%d", (unsigned) this->range_window_.size(), this->range_expected_mm_,
             this->range_tolerance_mm_);
    return;
  }
  std::sort(v.begin(), v.end());
  size_t n = v.size();
  float median = n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0f;
  snprintf(buf, len, "median=%.0f min=%.0f max=%.0f n=%u/%u want=%d+/-%d spread<=%d", median, v.front(), v.back(),
           (unsigned) n, (unsigned) this->range_window_.size(), this->range_expected_mm_, this->range_tolerance_mm_,
           this->range_max_spread_mm_);
}

void GDOWhiteSelfTest::finish_range_(uint32_t now, bool passed) {
  if (passed)
    this->target_found_callbacks_.call();
  this->attempt_ = 1;
  this->prev_attempt_results_.clear();
  this->enter_attempt_(now);
}

// ---- Terminal block -------------------------------------------------------

void GDOWhiteSelfTest::set_outputs_(bool relay, bool str) {
  this->relay_pin_->digital_write(relay);
  this->str_pin_->digital_write(str);
}

bool GDOWhiteSelfTest::burst_matches_(bool want_open) {
  // loop() only runs every ~16ms, so take a 1ms burst each pass. IN has its
  // pull-up on: high = open, low = pulled closed by the relay or STR.
  bool all = true;
  for (int i = 0; i < 10; i++) {
    bool match = this->input_pin_->digital_read() == want_open;
    if (this->state_ == State::STEP) {
      this->step_samples_++;
      if (match)
        this->step_matches_++;
    }
    all = all && match;
    delayMicroseconds(100);
  }
  return all;
}

void GDOWhiteSelfTest::enter_attempt_(uint32_t now) {
  this->begin_attempt_();
  this->contact_ = false;
  this->step_index_ = 0;
  this->last_prompt_ = now;
  this->status_("waiting for harness: press the terminal block (attempt %u/%u)", this->attempt_,
                this->max_attempts_);
  this->waiting_callbacks_.call(this->attempt_);
  this->enter_step_(now);
}

// The first step waits for the block to land; every other step only for the
// output to switch and IN to settle.
uint32_t GDOWhiteSelfTest::step_timeout_() const {
  return this->step_index_ == 0 ? this->contact_timeout_ : STEP_TIMEOUT_MS;
}

void GDOWhiteSelfTest::enter_step_(uint32_t now) {
  const Step &step = STEPS[this->step_index_];
  this->set_outputs_(step.relay, step.str);
  this->state_ = State::STEP;
  this->state_started_ = now;
  this->stable_since_ = 0;
  this->step_samples_ = 0;
  this->step_matches_ = 0;
}

void GDOWhiteSelfTest::finish_step_(uint32_t now, bool passed) {
  const Step &step = STEPS[this->step_index_];
  const bool awaiting_contact = !step.want_open && !this->contact_;
  const uint32_t timeout_ms = this->step_timeout_();
  const char *want = step.want_open ? "open" : "closed";
  char detail[192];
  if (passed) {
    if (awaiting_contact) {
      this->contact_ = true;
      this->status_("block contact: running terminal tests (attempt %u/%u)", this->attempt_, this->max_attempts_);
    }
    snprintf(detail, sizeof(detail), "%s after %" PRIu32 "ms", want, this->stable_since_ - this->state_started_);
    this->add_(step.name, Verdict::PASS, detail);
  } else if (awaiting_contact) {
    // No sign of the block yet: either it isn't on, or this output is dead
    // (a later "closed" check passing tells which).
    snprintf(detail, sizeof(detail), "want closed, IN never closed in %" PRIu32 "ms (no block contact yet, or %s)",
             timeout_ms, step.hint);
    this->add_(step.name, Verdict::FAIL, detail);
  } else {
    // How often IN was at the wanted level separates "never" (a dead or stuck
    // part) from "sometimes" (the block slipping or a bad contact).
    unsigned pct = this->step_samples_ ? (unsigned) (this->step_matches_ * 100 / this->step_samples_) : 0;
    snprintf(detail, sizeof(detail), "want %s, IN %s %u%% of %" PRIu32 "ms (%s%s)", want, want, pct, timeout_ms,
             pct > 0 ? "intermittent: block contact? or " : "", step.hint);
    this->add_(step.name, Verdict::FAIL, detail);
  }

  this->step_index_++;
  // Without contact, the "open" check after a failed "closed" one proves
  // nothing (a missing block reads open too): skip it.
  if (!passed && awaiting_contact && this->step_index_ < STEP_COUNT && STEPS[this->step_index_].want_open)
    this->step_index_++;

  if (this->step_index_ < STEP_COUNT) {
    this->enter_step_(now);
  } else {
    this->set_outputs_(false, false);
    this->finish_attempt_(now);
  }
}

// Ends a block attempt: retries on failure while attempts remain (a slipping
// block), otherwise commits the attempt's results and moves on.
void GDOWhiteSelfTest::finish_attempt_(uint32_t now) {
  if (!this->contact_) {
    // The block never touched during this attempt.
    if (!this->prev_attempt_results_.empty()) {
      // Not re-applied after a failed attempt: report that attempt.
      this->status_("no block contact for attempt %u/%u", this->attempt_, this->max_attempts_);
      this->attempt_results_ = this->prev_attempt_results_;
      this->attempt_--;
    } else {
      this->attempt_results_.clear();
      char detail[160];
      snprintf(detail, sizeof(detail),
               "IN never read closed: not in %" PRIu32
               "s with the relay on, nor with STR on (block not pressed, IN open, or both outputs dead)",
               this->contact_timeout_ / 1000);
      this->add_("terminal_contact", Verdict::FAIL, detail);
    }
  } else if (this->attempt_failure_() != nullptr && this->attempt_ < this->max_attempts_) {
    this->status_("attempt %u/%u failed (%s): re-apply the block", this->attempt_, this->max_attempts_,
                  this->attempt_failure_()->name.c_str());
    this->prev_attempt_results_ = this->attempt_results_;
    this->attempt_++;
    this->enter_attempt_(now);
    return;
  }

  this->commit_attempt_("terminal_attempts");
  this->state_ = State::WIFI_WAIT;
  this->state_started_ = now;
}

}  // namespace gdo_selftest
}  // namespace esphome

#endif  // USE_SENSOR

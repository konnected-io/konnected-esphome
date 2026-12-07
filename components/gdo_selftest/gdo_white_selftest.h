#pragma once

#include "esphome/core/defines.h"

// Only the GDO White build has a range sensor; every .cpp in this component is
// compiled into the blaQ build too, where the sensor component isn't loaded.
#ifdef USE_SENSOR

#include <vector>

#include "esphome/components/sensor/sensor.h"
#include "esphome/core/hal.h"

#include "selftest_base.h"

namespace esphome {
namespace gdo_selftest {

/// Hardware self-test for the GDO White (GDOv2-S), driven from loop() so
/// nothing blocks. Two harness stages, in order:
///
/// 1. Range: the unit sits under a box of known height. The VL53L0X must read
///    it steadily (a full window of readings, median near the expected
///    distance, small spread). Waits for the box rather than failing fast.
///
/// 2. Terminal block: a hand-held block wires both outputs onto the INPUT:
///    the DOOR relay's contacts across IN and GND, and the low-side STR-
///    output straight to IN. Either output turning on pulls IN closed
///    (low). The outputs are only ever switched one at a time: relay on,
///    relay off, STR on, STR off, and IN must follow each. The first check
///    (relay on) also waits for the block to land.
///
/// IN keeps its pull-up throughout, so a block that slips reads "open". Every
/// "closed" check is therefore proof of contact, and every "open" check sits
/// after one. Each check waits for a steady level rather than failing on the
/// first glitch. A failed attempt prompts for the block again and retries, up
/// to max_attempts.
class GDOWhiteSelfTest : public SelfTestBase {
 public:
  void set_input_pin(InternalGPIOPin *pin) { this->input_pin_ = pin; }
  void set_relay_pin(InternalGPIOPin *pin) { this->relay_pin_ = pin; }
  void set_str_pin(InternalGPIOPin *pin) { this->str_pin_ = pin; }
  /// The same object twice: the sensor for readings, the component to see
  /// whether its setup failed (no sensor answering on I2C).
  void set_range_sensor(sensor::Sensor *sensor, Component *component) {
    this->range_sensor_ = sensor;
    this->range_component_ = component;
  }
  void set_range_expected_mm(int mm) { this->range_expected_mm_ = mm; }
  void set_range_tolerance_mm(int mm) { this->range_tolerance_mm_ = mm; }
  void set_range_max_spread_mm(int mm) { this->range_max_spread_mm_ = mm; }
  void set_range_timeout(uint32_t ms) { this->range_timeout_ = ms; }

  void setup() override;
  void loop() override;
  void dump_config() override;

  /// Called when the unit starts waiting for the range box, and every few
  /// seconds while it keeps waiting.
  template<typename F> void add_on_waiting_for_target_callback(F &&callback) {
    this->target_waiting_callbacks_.add(std::forward<F>(callback));
  }
  /// Called once the range test passes.
  template<typename F> void add_on_target_found_callback(F &&callback) {
    this->target_found_callbacks_.add(std::forward<F>(callback));
  }

 protected:
  enum class State : uint8_t { WAIT_START, RANGE_WAIT, STEP, WIFI_WAIT, DONE };

  void on_range_(float meters);
  bool range_window_ok_() const;
  void range_stats_(char *buf, size_t len) const;
  void finish_range_(uint32_t now, bool passed);

  void set_outputs_(bool relay, bool str);
  /// Reads IN a few times; true if every sample matched `want_open`.
  bool burst_matches_(bool want_open);
  void enter_attempt_(uint32_t now);
  void enter_step_(uint32_t now);
  uint32_t step_timeout_() const;
  void finish_step_(uint32_t now, bool passed);
  void finish_attempt_(uint32_t now);

  InternalGPIOPin *input_pin_{nullptr};
  InternalGPIOPin *relay_pin_{nullptr};
  InternalGPIOPin *str_pin_{nullptr};
  sensor::Sensor *range_sensor_{nullptr};
  Component *range_component_{nullptr};
  int range_expected_mm_{140};
  int range_tolerance_mm_{5};
  int range_max_spread_mm_{5};
  uint32_t range_timeout_{45000};

  State state_{State::WAIT_START};
  uint32_t state_started_{0};
  uint32_t last_prompt_{0};

  // Range: the latest readings in mm (NAN = no target / no reading)
  std::vector<float> range_window_;
  uint32_t range_valid_{0};
  uint32_t range_invalid_{0};
  bool range_locked_{false};

  // Terminal block
  bool contact_{false};  // a "closed" check has passed this attempt
  uint8_t step_index_{0};
  uint32_t stable_since_{0};   // 0 = not at the expected level
  uint32_t step_samples_{0};
  uint32_t step_matches_{0};
  // The previous attempt's results, reported if the block isn't re-applied.
  std::vector<Result> prev_attempt_results_;

  CallbackManager<void()> target_waiting_callbacks_;
  CallbackManager<void()> target_found_callbacks_;
};

class WaitingForTargetTrigger : public Trigger<> {
 public:
  explicit WaitingForTargetTrigger(GDOWhiteSelfTest *parent) {
    parent->add_on_waiting_for_target_callback([this]() { this->trigger(); });
  }
};

class TargetFoundTrigger : public Trigger<> {
 public:
  explicit TargetFoundTrigger(GDOWhiteSelfTest *parent) {
    parent->add_on_target_found_callback([this]() { this->trigger(); });
  }
};

}  // namespace gdo_selftest
}  // namespace esphome

#endif  // USE_SENSOR

#pragma once

#include <string>
#include <vector>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome {
namespace gdo_selftest {

/// What every GDO self-test firmware shares: the result list, the KTEST report
/// contract, harness attempts, the WiFi scan and chip info. Each model's test
/// sequence lives in a subclass (GDOSelfTest for the blaQ, GDOWhiteSelfTest for
/// the GDO White) that drives its own state machine from loop().
///
/// Results are logged as `KTEST <name> <PASS|FAIL|INFO> <detail>` lines,
/// bracketed by `KTEST BEGIN` / `KTEST END <verdict>`, and the whole block is
/// re-printed every report_interval so a host that attaches late still gets it.
/// Progress is logged as `KTEST STATUS <text>` while the test runs.
///
/// A hand-held harness may slip, so harness tests run as attempts: results go
/// into attempt_results_, and only the last attempt's are committed.
class SelfTestBase : public Component {
 public:
  void set_model(const char *model) { this->model_ = model; }
  void set_min_rssi(int rssi) { this->min_rssi_ = rssi; }
  void set_report_interval(uint32_t ms) { this->report_interval_ = ms; }
  void set_contact_timeout(uint32_t ms) { this->contact_timeout_ = ms; }
  void set_max_attempts(uint8_t attempts) { this->max_attempts_ = attempts; }
  /// Also write the KTEST lines to UART0 (TX GPIO43). On boards whose USB
  /// port is a USB-serial bridge on UART0, not the S3's native USB.
  void set_report_uart0(bool on) { this->report_uart0_ = on; }

  float get_setup_priority() const override { return setup_priority::LATE; }

  bool is_done() const { return this->done_; }
  bool passed() const;

  /// Called with the attempt number (1-based) when the unit starts waiting
  /// for the harness, and again every few seconds while it keeps waiting.
  template<typename F> void add_on_waiting_for_contact_callback(F &&callback) {
    this->waiting_callbacks_.add(std::forward<F>(callback));
  }

 protected:
  enum class Verdict : uint8_t { PASS, FAIL, INFO };

  struct Result {
    std::string name;
    Verdict verdict;
    std::string detail;
  };

  void add_(const std::string &name, Verdict verdict, const std::string &detail);
  /// Logs a KTEST line, and mirrors it to UART0 if enabled.
  void emit_(const char *line);
  void status_(const char *fmt, ...) __attribute__((format(printf, 2, 3)));

  // Attempts
  void begin_attempt_();
  /// First failed result of the attempt in progress, or nullptr.
  const Result *attempt_failure_() const;
  /// Commits the attempt's results plus an `<attempts_name> INFO n/max` line.
  void commit_attempt_(const char *attempts_name);

  /// True once the WiFi scan has results, or it has had long enough.
  bool wifi_ready_(uint32_t now) const;
  void finish_wifi_();
  void add_chip_info_();
  /// Records the WiFi and chip results and moves to the report phase.
  void finish_(uint32_t now);
  /// Prints the report every report_interval; call from loop() once done.
  void loop_report_(uint32_t now);
  void report_();

  const char *model_{""};
  int min_rssi_{-80};
  uint32_t report_interval_{3000};
  uint32_t contact_timeout_{45000};
  uint8_t max_attempts_{3};
  bool report_uart0_{false};
  bool uart0_ready_{false};

  uint32_t test_started_{0};
  uint32_t last_report_{0};
  bool done_{false};

  uint8_t attempt_{0};
  bool in_attempt_{false};
  std::vector<Result> attempt_results_;
  std::vector<Result> results_;

  CallbackManager<void(uint8_t)> waiting_callbacks_;
};

class WaitingForContactTrigger : public Trigger<uint8_t> {
 public:
  explicit WaitingForContactTrigger(SelfTestBase *parent) {
    parent->add_on_waiting_for_contact_callback([this](uint8_t attempt) { this->trigger(attempt); });
  }
};

}  // namespace gdo_selftest
}  // namespace esphome

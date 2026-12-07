#pragma once

#include "selftest_base.h"

namespace esphome {
namespace gdo_selftest {

/// Hardware self-test for the GDO blaQ (GDOv2-Q), driven from loop() so
/// nothing blocks.
///
/// The Security+ wire is a single shared line, and the blaQ hears its own
/// transmissions, so with a pull-up on the bus (the test harness) every byte
/// sent on TX must come back on RX. That one loopback covers the TX transistor,
/// the RX divider/inverter, protection parts, both GPIOs and the terminal block.
///
/// The harness may be hand-held against the terminals, so the bus tests wait
/// for contact (the line held up steadily), and a failed attempt waits for
/// contact again and retries, up to max_attempts.
class GDOSelfTest : public SelfTestBase {
 public:
  void set_pins(int tx, int rx) {
    this->tx_pin_ = tx;
    this->rx_pin_ = rx;
  }

  void setup() override;
  void loop() override;
  void dump_config() override;

 protected:
  enum class State : uint8_t { WAIT_START, WAIT_CONTACT, IDLE_CHECK, ECHO_SEND, ECHO_WAIT, WIFI_WAIT, DONE };

  bool configure_uart_(uint32_t baud, bool even_parity);
  void enter_wait_contact_(uint32_t now);
  void finish_attempt_(uint32_t now, bool timed_out);
  void finish_idle_check_();
  void finish_echo_();

  int tx_pin_{-1};
  int rx_pin_{-1};

  State state_{State::WAIT_START};
  uint32_t state_started_{0};
  bool uart_installed_{false};
  bool uart_ok_{true};

  // Harness contact detection
  uint32_t contact_since_{0};  // 0 = no contact yet
  uint32_t last_prompt_{0};

  // Idle check sampling
  uint32_t idle_samples_{0};
  uint32_t idle_busy_{0};

  // Which echo configuration is running (index into ECHO_CONFIGS)
  uint8_t echo_index_{0};
};

}  // namespace gdo_selftest
}  // namespace esphome

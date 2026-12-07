#include "selftest_base.h"

#include <algorithm>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "driver/uart.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_system.h"

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace gdo_selftest {

static const char *const TAG = "ktest";

// Bumped whenever the shape or meaning of a report line changes, so the host
// can refuse a mismatch. Must match SelfTestReport::FORMAT in cli-flash-tool.
static const int REPORT_FORMAT = 2;

// From boot: the scan normally finishes well within this.
static const uint32_t WIFI_TIMEOUT_MS = 20000;

static const char *verdict_str(bool pass) { return pass ? "PASS" : "FAIL"; }

void SelfTestBase::add_(const std::string &name, Verdict verdict, const std::string &detail) {
  (this->in_attempt_ ? this->attempt_results_ : this->results_).push_back({name, verdict, detail});
  const char *v = verdict == Verdict::PASS ? "PASS" : verdict == Verdict::FAIL ? "FAIL" : "INFO";
  ESP_LOGI(TAG, "%s: %s %s", name.c_str(), v, detail.c_str());
}

void SelfTestBase::emit_(const char *line) {
  ESP_LOGI(TAG, "%s", line);
  if (!this->report_uart0_)
    return;
  if (!this->uart0_ready_) {
    // The logger owns the native USB console; UART0 is otherwise unused here.
    uart_config_t cfg = {};
    cfg.baud_rate = 115200;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_DEFAULT;
    // A TX buffer big enough for a whole report, so writes never block loop().
    if (uart_driver_install(UART_NUM_0, 256, 4096, 0, nullptr, 0) != ESP_OK ||
        uart_param_config(UART_NUM_0, &cfg) != ESP_OK ||
        uart_set_pin(UART_NUM_0, 43, 44, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
      ESP_LOGE(TAG, "UART0 report mirror unavailable");
      this->report_uart0_ = false;
      return;
    }
    this->uart0_ready_ = true;
  }
  uart_write_bytes(UART_NUM_0, line, strlen(line));
  uart_write_bytes(UART_NUM_0, "\r\n", 2);
}

void SelfTestBase::status_(const char *fmt, ...) {
  char buf[128];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  char line[144];
  snprintf(line, sizeof(line), "KTEST STATUS %s", buf);
  this->emit_(line);
}

void SelfTestBase::begin_attempt_() {
  this->in_attempt_ = true;
  this->attempt_results_.clear();
}

const SelfTestBase::Result *SelfTestBase::attempt_failure_() const {
  for (const auto &r : this->attempt_results_) {
    if (r.verdict == Verdict::FAIL)
      return &r;
  }
  return nullptr;
}

void SelfTestBase::commit_attempt_(const char *attempts_name) {
  this->in_attempt_ = false;
  this->results_.insert(this->results_.end(), this->attempt_results_.begin(), this->attempt_results_.end());
  char detail[32];
  snprintf(detail, sizeof(detail), "%u/%u", this->attempt_, this->max_attempts_);
  this->add_(attempts_name, Verdict::INFO, detail);
}

bool SelfTestBase::wifi_ready_(uint32_t now) const {
  auto *wifi = wifi::global_wifi_component;
  bool have_results = wifi != nullptr && !wifi->get_scan_result().empty();
  return have_results || now - this->test_started_ >= WIFI_TIMEOUT_MS;
}

void SelfTestBase::finish_wifi_() {
  auto *wifi = wifi::global_wifi_component;
  if (wifi == nullptr) {
    this->add_("wifi_scan", Verdict::FAIL, "wifi component missing");
    return;
  }

  struct Ap {
    std::string ssid;
    int rssi;
  };
  std::vector<Ap> aps;
  for (const auto &res : wifi->get_scan_result()) {
    StringRef ref = res.get_ssid();
    std::string ssid(ref.c_str(), ref.size());
    // Keep the report line parseable: no quotes or control characters.
    for (auto &c : ssid) {
      if (c == '"' || c < 0x20 || c > 0x7E)
        c = '?';
    }
    aps.push_back({ssid, res.get_rssi()});
  }

  if (aps.empty()) {
    this->add_("wifi_scan", Verdict::FAIL, "no access points found (antenna / RF fault)");
    return;
  }

  std::sort(aps.begin(), aps.end(), [](const Ap &a, const Ap &b) { return a.rssi > b.rssi; });
  char detail[64];
  snprintf(detail, sizeof(detail), "aps=%u best=%d min=%d", (unsigned) aps.size(), aps[0].rssi, this->min_rssi_);
  this->add_("wifi_scan", aps[0].rssi >= this->min_rssi_ ? Verdict::PASS : Verdict::FAIL, detail);

  // Report the strongest few so the host can apply a site-specific check
  // (e.g. "office SSID at >= -60 dBm") without reflashing.
  size_t shown = std::min(aps.size(), (size_t) 8);
  for (size_t i = 0; i < shown; i++) {
    char line[64];
    snprintf(line, sizeof(line), "%d \"%s\"", aps[i].rssi, aps[i].ssid.c_str());
    this->add_("wifi_ap", Verdict::INFO, line);
  }
}

void SelfTestBase::add_chip_info_() {
  // The chip's real size (from its JEDEC ID), not the size the image was built
  // for: catches a unit populated with the wrong flash part.
  uint32_t flash_size = 0;
  esp_flash_get_physical_size(nullptr, &flash_size);
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  char detail[96];
  snprintf(detail, sizeof(detail), "rev=%u cores=%u flash=%" PRIu32 "KB free_heap=%" PRIu32, chip.revision,
           chip.cores, flash_size / 1024, esp_get_free_heap_size());
  this->add_("chip", Verdict::INFO, detail);
}

void SelfTestBase::finish_(uint32_t now) {
  this->finish_wifi_();
  this->add_chip_info_();
  this->done_ = true;
  this->last_report_ = 0;
  ESP_LOGI(TAG, "Self-test complete: %s", verdict_str(this->passed()));
}

void SelfTestBase::loop_report_(uint32_t now) {
  if (this->last_report_ == 0 || now - this->last_report_ >= this->report_interval_) {
    this->last_report_ = now ? now : 1;
    this->report_();
  }
}

bool SelfTestBase::passed() const {
  if (!this->done_)
    return false;
  for (const auto &r : this->results_) {
    if (r.verdict == Verdict::FAIL)
      return false;
  }
  return true;
}

void SelfTestBase::report_() {
  // get_mac_address() (std::string) moved to alloc_helpers.h in ESPHome
  // 2026.11; the buffer form is in helpers.h on both sides of that change.
  char mac[MAC_ADDRESS_BUFFER_SIZE];
  get_mac_address_into_buffer(mac);
  char line[256];
  snprintf(line, sizeof(line), "KTEST BEGIN format=%d fw=%s mac=%s model=%s", REPORT_FORMAT,
           ESPHOME_PROJECT_VERSION, mac, this->model_);
  this->emit_(line);
  for (const auto &r : this->results_) {
    const char *v = r.verdict == Verdict::PASS ? "PASS" : r.verdict == Verdict::FAIL ? "FAIL" : "INFO";
    snprintf(line, sizeof(line), "KTEST %s %s %s", r.name.c_str(), v, r.detail.c_str());
    this->emit_(line);
  }
  snprintf(line, sizeof(line), "KTEST END %s", verdict_str(this->passed()));
  this->emit_(line);
}

}  // namespace gdo_selftest
}  // namespace esphome

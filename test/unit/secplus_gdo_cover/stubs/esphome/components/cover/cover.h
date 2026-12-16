// Host-test stub of esphome/components/cover/cover.h. Mirrors the parts of the
// real Cover the secplus_gdo cover uses, and records every publish_state()
// call: what was published is what the native API, MQTT and the web server's
// /events stream would have seen.
#pragma once
#include <optional>
#include <vector>

#include "esphome/core/component.h"

namespace esphome {
namespace cover {

const float COVER_OPEN = 1.0f;
const float COVER_CLOSED = 0.0f;

enum CoverOperation : uint8_t {
  COVER_OPERATION_IDLE = 0,
  COVER_OPERATION_OPENING,
  COVER_OPERATION_CLOSING,
};

class CoverTraits {
 public:
  void set_supports_stop(bool v) { this->stop_ = v; }
  void set_supports_toggle(bool v) { this->toggle_ = v; }
  void set_supports_position(bool v) { this->position_ = v; }

 protected:
  bool stop_{false}, toggle_{false}, position_{false};
};

class CoverCall {
 public:
  CoverCall &set_command_open() { this->position_ = COVER_OPEN; return *this; }
  CoverCall &set_command_close() { this->position_ = COVER_CLOSED; return *this; }
  CoverCall &set_command_stop() { this->stop_ = true; return *this; }
  CoverCall &set_command_toggle() { this->toggle_ = true; return *this; }
  CoverCall &set_position(float p) { this->position_ = p; return *this; }

  const optional<float> &get_position() const { return this->position_; }
  bool get_stop() const { return this->stop_; }
  bool get_toggle() const { return this->toggle_; }

 protected:
  optional<float> position_{};
  bool stop_{false};
  bool toggle_{false};
};

struct Published {
  float position;
  CoverOperation operation;
};

class Cover {
 public:
  virtual ~Cover() = default;

  // Real Cover: initialized to fully open and idle until something publishes.
  float position{COVER_OPEN};
  CoverOperation current_operation{COVER_OPERATION_IDLE};

  void publish_state(bool save = true) {
    (void) save;
    this->published.push_back({this->position, this->current_operation});
  }

  virtual CoverTraits get_traits() = 0;

  // Test hook
  std::vector<Published> published;

 protected:
  virtual void control(const CoverCall &call) = 0;
};

}  // namespace cover
}  // namespace esphome

// Host-test stub of esphome/core/automation.h: a Trigger that counts fires.
#pragma once

namespace esphome {

template<typename... Ts> class Trigger {
 public:
  void trigger(Ts...) { this->count++; }
  int count{0};
};

}  // namespace esphome

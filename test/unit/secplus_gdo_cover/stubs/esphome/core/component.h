// Host-test stub of esphome/core/component.h: only the scheduler calls the
// secplus_gdo cover uses. Timeouts are recorded, never run on their own; a
// test fires one explicitly with fire_timeout().
#pragma once
#include <cstdint>
#include <optional>
#include <functional>
#include <map>
#include <string>
#include <utility>

namespace esphome {

template<typename T> using optional = std::optional<T>;

class Component {
 public:
  virtual ~Component() = default;

  void set_timeout(const std::string &name, uint32_t, std::function<void()> &&f) {
    this->timeouts_[name] = std::move(f);
  }
  bool cancel_timeout(const std::string &name) { return this->timeouts_.erase(name) > 0; }

  // Test hooks
  bool has_timeout(const std::string &name) const { return this->timeouts_.count(name) > 0; }
  bool fire_timeout(const std::string &name) {
    auto it = this->timeouts_.find(name);
    if (it == this->timeouts_.end())
      return false;
    auto f = std::move(it->second);
    this->timeouts_.erase(it);
    f();
    return true;
  }

 protected:
  std::map<std::string, std::function<void()>> timeouts_;
};

}  // namespace esphome

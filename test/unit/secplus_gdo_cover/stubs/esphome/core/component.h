// Host-test stub of esphome/core/component.h: only the scheduler calls the
// secplus_gdo cover uses. Timeouts are recorded, never run on their own: a
// test fires one by name with fire_timeout(), or advances a virtual clock with
// run_for(), which fires every timeout that falls due, in order.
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

  // Like the real scheduler, a new timeout replaces a pending one of the same name.
  void set_timeout(const std::string &name, uint32_t ms, std::function<void()> &&f) {
    this->timeouts_[name] = {this->now_ + ms, std::move(f)};
  }
  bool cancel_timeout(const std::string &name) { return this->timeouts_.erase(name) > 0; }

  // Test hooks
  bool has_timeout(const std::string &name) const { return this->timeouts_.count(name) > 0; }

  // Fire a timeout now, however long it had left. Returns false if none is pending.
  bool fire_timeout(const std::string &name) {
    auto it = this->timeouts_.find(name);
    if (it == this->timeouts_.end())
      return false;
    if (it->second.first > this->now_)
      this->now_ = it->second.first;
    auto f = std::move(it->second.second);
    this->timeouts_.erase(it);
    f();
    return true;
  }

  // Advance the clock by `ms`, firing each timeout as its time comes. A timeout
  // that a callback schedules fires too, if it falls due within the window.
  void run_for(uint32_t ms) {
    const uint64_t end = this->now_ + ms;
    for (;;) {
      auto next = this->timeouts_.end();
      for (auto it = this->timeouts_.begin(); it != this->timeouts_.end(); ++it) {
        if (it->second.first <= end && (next == this->timeouts_.end() || it->second.first < next->second.first))
          next = it;
      }
      if (next == this->timeouts_.end())
        break;
      this->now_ = next->second.first;
      auto f = std::move(next->second.second);
      this->timeouts_.erase(next);
      f();
    }
    this->now_ = end;
  }

  // Milliseconds until a pending timeout fires, or -1 if none is pending.
  int64_t timeout_remaining(const std::string &name) const {
    auto it = this->timeouts_.find(name);
    return it == this->timeouts_.end() ? -1 : (int64_t) (it->second.first - this->now_);
  }

 protected:
  uint64_t now_{0};
  std::map<std::string, std::pair<uint64_t, std::function<void()>>> timeouts_;
};

}  // namespace esphome

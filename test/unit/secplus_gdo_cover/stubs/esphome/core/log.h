// Host-test stub of esphome/core/log.h. Discards log output, but keeps the
// arguments type-checked against the format string (printf attribute), so
// format bugs still surface as warnings.
#pragma once
#include <cstdio>

namespace esphome_test {
__attribute__((format(printf, 1, 2))) inline void log_discard(const char *, ...) {}
}  // namespace esphome_test

#define ESP_LOG_STUB_(tag, ...) \
  do { (void) (tag); ::esphome_test::log_discard(__VA_ARGS__); } while (0)
#define ESP_LOGE(tag, ...) ESP_LOG_STUB_(tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) ESP_LOG_STUB_(tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) ESP_LOG_STUB_(tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) ESP_LOG_STUB_(tag, __VA_ARGS__)
#define ESP_LOGV(tag, ...) ESP_LOG_STUB_(tag, __VA_ARGS__)

// Fake gdolib: records the door commands the cover sends and serves a status
// that a test sets, in place of a real opener.
#include "fake_gdo.h"

namespace fake_gdo {
// gdolib's state at boot, before the opener has reported anything.
static const gdo_status_t BOOT_STATUS = {
    GDO_DOOR_STATE_UNKNOWN, GDO_MOTOR_STATE_MAX, 0, -1,
};
gdo_status_t status = BOOT_STATUS;
Commands sent{};
void reset() {
  status = BOOT_STATUS;
  sent = {};
}
}  // namespace fake_gdo

esp_err_t gdo_get_status(gdo_status_t *s) {
  *s = fake_gdo::status;
  return ESP_OK;
}
esp_err_t gdo_door_open(void) { fake_gdo::sent.open++; return ESP_OK; }
esp_err_t gdo_door_close(void) { fake_gdo::sent.close++; return ESP_OK; }
esp_err_t gdo_door_stop(void) { fake_gdo::sent.stop++; return ESP_OK; }
esp_err_t gdo_door_toggle(void) { fake_gdo::sent.toggle++; return ESP_OK; }
esp_err_t gdo_door_move_to_target(uint32_t) { fake_gdo::sent.move++; return ESP_OK; }

const char *gdo_door_state_to_string(gdo_door_state_t state) {
  switch (state) {
    case GDO_DOOR_STATE_OPEN: return "open";
    case GDO_DOOR_STATE_CLOSED: return "closed";
    case GDO_DOOR_STATE_STOPPED: return "stopped";
    case GDO_DOOR_STATE_OPENING: return "opening";
    case GDO_DOOR_STATE_CLOSING: return "closing";
    default: return "unknown";
  }
}

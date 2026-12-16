// Host-test stub of gdolib's gdo.h: the door API the secplus_gdo cover calls.
// Enum values match gdolib. The commands are recorded by fake_gdo.cpp instead
// of being sent to an opener.
#pragma once
#include <cstdint>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1

typedef enum {
  GDO_DOOR_STATE_UNKNOWN = 0,
  GDO_DOOR_STATE_OPEN,
  GDO_DOOR_STATE_CLOSED,
  GDO_DOOR_STATE_STOPPED,
  GDO_DOOR_STATE_OPENING,
  GDO_DOOR_STATE_CLOSING,
  GDO_DOOR_STATE_MAX,
} gdo_door_state_t;

typedef struct {
  gdo_door_state_t door;
  int32_t door_position;  // 0-10000 [OPEN-CLOSED], -1 if unknown
} gdo_status_t;

esp_err_t gdo_get_status(gdo_status_t *status);
esp_err_t gdo_door_open(void);
esp_err_t gdo_door_close(void);
esp_err_t gdo_door_stop(void);
esp_err_t gdo_door_toggle(void);
esp_err_t gdo_door_move_to_target(uint32_t target);
const char *gdo_door_state_to_string(gdo_door_state_t state);

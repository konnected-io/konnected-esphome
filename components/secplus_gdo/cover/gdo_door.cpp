#include <cinttypes>
#include "esphome/core/log.h"
#include "gdo_door.h"

namespace esphome {
namespace secplus_gdo {

const char *TAG = "gdo_cover";

// How long after sending a close to wait before deciding the opener refused it (e.g. safety
// beam blocked). A close whose CLOSING update was lost looks the same until CLOSED arrives
// (issue #166), so wait until a door that really moved would have reported CLOSED: gdolib's
// measured close time plus a margin for the opener to react (about 1-3s on Sec+2.0 openers),
// and never less than CLOSE_WATCHDOG_MIN_MS. The minimum covers a close time not measured yet,
// and one measured on a faster door: gdolib measures it once and keeps it until "Reset door
// timings". A 12s door takes 13s from command to CLOSED.
static const uint32_t CLOSE_WATCHDOG_MIN_MS = 15000;
static const uint32_t CLOSE_WATCHDOG_MARGIN_MS = 5000;

static uint32_t close_watchdog_ms() {
    gdo_status_t status;
    if (gdo_get_status(&status) != ESP_OK) {
        return CLOSE_WATCHDOG_MIN_MS;
    }
    const uint32_t ms = status.close_ms + CLOSE_WATCHDOG_MARGIN_MS;
    return ms > CLOSE_WATCHDOG_MIN_MS ? ms : CLOSE_WATCHDOG_MIN_MS;
}

void GDODoor::set_state(gdo_door_state_t state, float position) {
    if (this->state_ == state && this->position == position) {
        return;
    }

    if (this->pre_close_active_) {
        // If we are in the pre-close state and the door is closing,
        // then it was triggered by something else and we need to cancel the pre-close
        if (state == GDO_DOOR_STATE_CLOSING) {
            this->cancel_timeout("pre_close");
            this->pre_close_active_ = false;
            if (this->pre_close_end_trigger) {
                this->pre_close_end_trigger->trigger();
            }
        } else {
            // If we are in the pre-close state, and the door is not closing, then do not update
            // the state so that the stop button remains active on the front end to cancel the closing operation
            return;
        }
    }

    ESP_LOGD(TAG, "Door state: %s, position: %.0f%%", gdo_door_state_to_string(state), position * 100.0f);
    this->prev_operation = this->current_operation; // save the previous operation

    switch (state) {
    case GDO_DOOR_STATE_OPEN:
        this->position = COVER_OPEN;
        this->current_operation = COVER_OPERATION_IDLE;
        break;
    case GDO_DOOR_STATE_CLOSED:
        this->position = COVER_CLOSED;
        this->current_operation = COVER_OPERATION_IDLE;
        break;
    case GDO_DOOR_STATE_OPENING:
        this->current_operation = COVER_OPERATION_OPENING;
        this->position = position;
        break;
    case GDO_DOOR_STATE_CLOSING:
        this->current_operation = COVER_OPERATION_CLOSING;
        this->position = position;
        break;
    case GDO_DOOR_STATE_STOPPED: // falls through
    case GDO_DOOR_STATE_MAX: // falls through
    default:
        this->current_operation = COVER_OPERATION_IDLE;
        this->position = position;
        break;
    }

    #ifdef USE_MQTT
    const bool state_changed = this->state_ != state;
    #endif

    // Record the new state before any early return, so the duplicate check above always
    // compares against what the opener last reported.
    this->state_ = state;

    #ifdef USE_MQTT
    // If MQTT component is enabled, skip position-only updates while the door is travelling
    // so they don't flood the broker. A change of door state is always published: OPEN and
    // CLOSED share COVER_OPERATION_IDLE, so comparing operations alone would drop the first
    // CLOSED after boot (the cover starts at COVER_OPEN) and any open<->closed change whose
    // OPENING/CLOSING event was missed.
    if (!state_changed && this->current_operation == this->prev_operation) { return; }
    #endif

    this->publish_state(false);
}

void GDODoor::do_action_after_warning(const cover::CoverCall& call) {
    if (this->pre_close_active_) {
        return;
    }

    this->cancel_timeout("close_watchdog");
    this->set_state(GDO_DOOR_STATE_CLOSING, this->position);

    ESP_LOGD(TAG, "WARNING for %" PRIu32 "ms", this->pre_close_duration_);
    if (this->pre_close_start_trigger) {
        this->pre_close_start_trigger->trigger();
    }

    this->set_timeout("pre_close", this->pre_close_duration_, [this, call]() {
        this->pre_close_active_ = false;
        if (this->pre_close_end_trigger) {
            this->pre_close_end_trigger->trigger();
        }
        this->do_action(call);
        const uint32_t watchdog_ms = close_watchdog_ms();
        ESP_LOGD(TAG, "Checking that the close started in %" PRIu32 "ms", watchdog_ms);
        this->set_timeout("close_watchdog", watchdog_ms, [this]() { this->check_close_started(); });
    });

    this->pre_close_active_ = true;
}

// The CLOSING state set before the pre-close warning is optimistic. If the opener refuses
// the close, its door state never changes, so gdolib sends no door event and nothing would
// ever revert it -- the cover sits at "Closing" and control() then ignores both Open
// ("already open") and Close ("already moving"). Re-sync to gdolib's actual state instead.
//
// A close whose CLOSING update was lost looks the same in gdolib's door state (still OPEN),
// so this runs only once a moving door would have reported CLOSED (close_watchdog_ms()), and
// trusts the Security+ 2.0 motor frame, which arrives separately from the door state.
void GDODoor::check_close_started() {
    if (this->current_operation != COVER_OPERATION_CLOSING) {
        return; // a real door event already moved us off the optimistic state
    }

    gdo_status_t status;
    if (gdo_get_status(&status) != ESP_OK || status.door == GDO_DOOR_STATE_CLOSING ||
        status.door == GDO_DOOR_STATE_UNKNOWN || status.door >= GDO_DOOR_STATE_MAX) {
        return;
    }

    // gdolib sets the motor ON from the opener's motor frame and back OFF whenever the door
    // settles, so ON here means the motor ran after the last settled state: the close started.
    if (status.motor == GDO_MOTOR_STATE_ON) {
        ESP_LOGW(TAG, "Door state is %s but the motor is running; assuming the close started",
                 gdo_door_state_to_string(status.door));
        return;
    }

    float position = status.door_position < 0 ? this->position : (float)(10000 - status.door_position) / 10000.0f;
    ESP_LOGW(TAG, "Opener did not start closing; restoring door state %s", gdo_door_state_to_string(status.door));
    this->set_state(status.door, position);
}

void GDODoor::do_action(const cover::CoverCall& call) {
    if (call.get_toggle()) {
        ESP_LOGD(TAG, "Sending TOGGLE action");
        gdo_door_toggle();
        return;
    }

    if (call.get_position().has_value()) {
        auto pos = *call.get_position();
        if (pos == COVER_OPEN) {
            if (this->toggle_only_) {
                ESP_LOGD(TAG, "Sending TOGGLE action");
                gdo_door_toggle();
                if (this->state_ == GDO_DOOR_STATE_STOPPED && this->prev_operation == COVER_OPERATION_OPENING) {
                    // If the door was stopped while opening, then we need to toggle to stop, then toggle again to open,
                    this->set_timeout("stop_door", 1000, [=]() {
                        gdo_door_stop();
                    });
                    this->set_timeout("open_door", 2000, [=]() {
                        gdo_door_toggle();
                    });
                }
            } else {
                ESP_LOGD(TAG, "Sending OPEN action");
                gdo_door_open();
            }
        } else if (pos == COVER_CLOSED) {
            if (this->toggle_only_) {
                ESP_LOGD(TAG, "Sending TOGGLE action");
                gdo_door_toggle();
                if (this->state_ == GDO_DOOR_STATE_STOPPED && this->prev_operation == COVER_OPERATION_CLOSING) {
                    // If the door was stopped while closing, then we need to toggle to stop, then toggle again to close,
                    this->set_timeout("stop_door", 1000, [=]() {
                        gdo_door_stop();
                    });
                    this->set_timeout("close_door", 2000, [=]() {
                        gdo_door_toggle();
                    });
                }
            } else {
                ESP_LOGD(TAG, "Sending CLOSE action");
                gdo_door_close();
            }
        } else {
            ESP_LOGD(TAG, "Moving garage door to position %f", pos);
            gdo_door_move_to_target(10000 - (pos * 10000));
        }
    }
}

void GDODoor::control(const cover::CoverCall& call) {
    if (!this->synced_) {
        this->publish_state(false);
        return;
    }

    if (call.get_stop()) {
        ESP_LOGD(TAG, "Stop command received");
        this->cancel_pre_close_warning();
        gdo_door_stop();
        return;
    }

    if (call.get_toggle()) {
        ESP_LOGD(TAG, "Toggle command received");
        if (this->pre_close_active_) {
            this->cancel_pre_close_warning();
        } else if (this->current_operation == COVER_OPERATION_OPENING ||
                   this->current_operation == COVER_OPERATION_CLOSING) {
            this->do_action(call);
        } else if (this->position != COVER_CLOSED) {
            this->target_position_ = COVER_CLOSED;
            this->do_action_after_warning(call);
        } else {
            this->target_position_ = COVER_OPEN;
            this->do_action(call);
        }

        return;
    }

    if (call.get_position().has_value()) {
        auto pos = *call.get_position();
        if (this->position == pos) {
            ESP_LOGD(TAG, "Door is already %s", pos == COVER_OPEN ? "open" : "closed");
            this->publish_state(false);
            return;
        }

        if ((this->current_operation == COVER_OPERATION_OPENING && pos > this->position) ||
            (this->current_operation == COVER_OPERATION_CLOSING && pos < this->position)) {
            ESP_LOGD(TAG, "Door is already moving in target direction; target position: %.0f%%", *this->target_position_);
            this->publish_state(false);
            return;
        }

        if (this->pre_close_active_) {
            // don't start the pre-close again if the door is already going to close.
            if (pos < this->position) {
                ESP_LOGD(TAG, "Door is already closing");
                this->publish_state(false);
                return;
            }

            ESP_LOGD(TAG, "Canceling pending action");
            this->cancel_timeout("pre_close");
            this->pre_close_active_ = false;
            if (this->pre_close_end_trigger) {
                this->pre_close_end_trigger->trigger();
            }
        }

        if (this->current_operation == COVER_OPERATION_OPENING ||
            this->current_operation == COVER_OPERATION_CLOSING) {
            ESP_LOGD(TAG, "Door is in motion - Sending STOP action");
            gdo_door_stop();
        }

        if (pos == COVER_OPEN) {
            ESP_LOGD(TAG, "Open command received");
            this->do_action(call);
        } else if (pos == COVER_CLOSED) {
            ESP_LOGD(TAG, "Close command received");
            this->do_action_after_warning(call);
        } else {
            ESP_LOGD(TAG, "Move to position %f command received", pos);
            if (pos < this->position) {
                ESP_LOGV(TAG, "Current position: %f; Intended position: %f; Door will move down after warning", this->position, pos);
                this->do_action_after_warning(call);
            } else {
                ESP_LOGV(TAG, "Current position: %f; Intended position: %f; Door will move up immediately", this->position, pos);
                this->do_action(call);
            }
        }

        this->target_position_ = pos;
    }
}

void GDODoor::cancel_pre_close_warning() {
    if (this->pre_close_active_) {
        ESP_LOGD(TAG, "Canceling pending pre-close warning");
        this->cancel_timeout("pre_close");
        this->pre_close_active_ = false;
        if (this->pre_close_end_trigger) {
            this->pre_close_end_trigger->trigger();
        }
        this->set_state(GDO_DOOR_STATE_OPEN, this->position);
        this->publish_state(false);
    }
}

} // namespace secplus_gdo
} // namespace esphome

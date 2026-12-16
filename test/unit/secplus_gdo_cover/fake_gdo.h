#pragma once
#include "gdo.h"

namespace fake_gdo {
struct Commands {
  int open, close, stop, toggle, move;
};
extern gdo_status_t status;  // what gdo_get_status() returns
extern Commands sent;        // door commands the cover has sent
void reset();
}  // namespace fake_gdo

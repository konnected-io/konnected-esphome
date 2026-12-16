# Host-side tests for the secplus_gdo cover. Needs only a C++17 compiler.
#
#   make -C test/unit/secplus_gdo_cover          # build and run, with and without USE_MQTT
#   make -C test/unit/secplus_gdo_cover COVER_DIR=/path/to/other/cover   # test another copy

ROOT      := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
COVER_DIR ?= $(ROOT)/../../../components/secplus_gdo/cover
BUILD     ?= $(ROOT)/build
CXX       ?= c++
CXXFLAGS  ?= -std=c++17 -Wall -Wextra -Wno-unused-parameter -Wno-inconsistent-missing-override -Werror=format -g

# Stubs come after the component directory: gdo_door.h includes "automation.h"
# and "gdo.h" by quoted name, and the real automation.h sits next to it.
INCLUDES  := -I$(COVER_DIR) -I$(ROOT)/stubs -I$(ROOT)
SOURCES   := $(ROOT)/test_gdo_door.cpp $(ROOT)/fake_gdo.cpp $(COVER_DIR)/gdo_door.cpp
HEADERS   := $(wildcard $(ROOT)/*.h $(ROOT)/stubs/*.h $(ROOT)/stubs/*/*/*.h $(ROOT)/stubs/*/*/*/*.h $(COVER_DIR)/*.h)

.PHONY: test clean
test: $(BUILD)/test_mqtt $(BUILD)/test_no_mqtt
	@status=0; \
	$(BUILD)/test_mqtt || status=1; echo; \
	$(BUILD)/test_no_mqtt || status=1; \
	exit $$status

$(BUILD)/test_mqtt: $(SOURCES) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -DUSE_MQTT $(INCLUDES) $(SOURCES) -o $@

$(BUILD)/test_no_mqtt: $(SOURCES) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(SOURCES) -o $@

clean:
	rm -rf $(BUILD)

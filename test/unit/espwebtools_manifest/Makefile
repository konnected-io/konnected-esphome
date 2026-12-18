# Tests for scripts/update-espwebtools-manifests.rb. Needs only Ruby (stdlib + bundled minitest).
#
#   make -C test/unit/espwebtools_manifest
#   make -C test/unit/espwebtools_manifest SCRIPT=/path/to/other/update-espwebtools-manifests.rb

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))

.PHONY: test
test:
	MT_NO_PLUGINS=1 SCRIPT=$(SCRIPT) ruby $(ROOT)/test_manifest.rb

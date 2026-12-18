# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

This repository contains ESPHome firmware configurations for Konnected IoT devices (alarm panels and garage door openers). It includes custom ESPHome components written in C++ and Python, along with YAML configuration files.

## Build Commands

Compile a firmware configuration:
```bash
esphome compile <config-file>.yaml
```

Compile and upload to a connected device:
```bash
esphome run <config-file>.yaml
```

Validate a configuration without compiling:
```bash
esphome config <config-file>.yaml
```

## Architecture

### Top-Level YAML Files
Main device firmware templates (e.g., `alarm-panel-pro-esp32-wifi.yaml`, `garage-door-GDOv2-Q.yaml`). These are the entry points imported by ESPHome Dashboard via `dashboard_import`. Each template:
- Defines substitution variables for customization
- Imports packages from `packages/` directory via remote GitHub reference
- Configures device-specific GPIO pin mappings

### Packages (`packages/`)
Reusable YAML modules that provide specific features:
- `core-esp32.yaml`, `core-esp32-s3.yaml`, `core-esp8266.yaml` - Base ESPHome configuration per platform
- `alarm-panel/zone*.yaml` - Individual zone sensor configurations
- `secplus-gdo.yaml` - Complete Security+ garage door opener integration
- Feature packages: `wifi.yaml`, `ethernet.yaml`, `mdns.yaml`, `status-led.yaml`, `warning-beep.yaml`, etc.

### Custom Components (`components/`)

**secplus_gdo** - Security+ garage door opener component (GPLv3):
- `__init__.py` - ESPHome component registration and code generation
- `secplus_gdo.h/.cpp` - Main component class with event callbacks
- Subfolders for ESPHome entity platforms: `cover/`, `light/`, `lock/`, `sensor/`, `binary_sensor/`, `switch/`, `select/`, `number/`
- Depends on external library: `github://konnected-io/gdolib`

**mdns** - Modified mDNS component for Konnected service advertisement

**gdo_selftest** - Hardware self-test firmware for the GDO blaQ and GDO White, used only by the
`garage-door-GDOv2-*-selftest.yaml` configs (see below). `model:` picks the test class:
`GDOv2-Q` (default; `gdo_selftest.cpp`, drives the bus UART directly, not via gdolib) or
`GDOv2-S` (`gdo_white_selftest.cpp`). Both share `selftest_base.cpp`: the report, harness
attempts, WiFi scan. The White class is wrapped in `#ifdef USE_SENSOR` because every .cpp and
.h in the component is compiled into the blaQ build too, where no sensor component exists.

## Self-Test Firmware (GDOv2-Q, GDOv2-S)

`garage-door-GDOv2-Q-selftest.yaml` (blaQ) and `garage-door-GDOv2-S-selftest.yaml` (White) are
*not* customer firmware. cli-flash-tool (`konnected-io/cli-flash-tool`, mode "Self-test +
flash") writes one to a unit (returned or new), reads the result over USB, then erases it and
writes the stock release. Each release publishes them as
`konnected-esphome-selftest-GDOv2-{Q,S}-<ver>.bin` (the slugs deliberately don't start with
`garage-door-GDOv2-`, so prefix-matching tools can't grab them). Neither is ever in an ESP Web
Tools manifest.

- **blaQ: no opener needed.** The Security+ wire is one shared line and the blaQ hears its own
  TX, so a harness (12V barrel jack plus a 2.2kΩ pull-up from that 12V to the data terminal,
  ground to ground) lets it loop bytes back: `bus_idle`, `echo_1200_8e1` (Sec+1.0),
  `echo_9600_8n1` (Sec+2.0). Without the pull-up the line reads 0V, which looks the same as a
  bus held low.
- **White: range box + terminal block.** The VL53L0X must read a box of known height (140mm)
  steadily: `range_sensor`. A press-on block wires DOOR across IN/GND and STR- straight to IN
  (STR is low-side: STR+ is always 12V, STR- sinks when on and floats when off). Either output pulls IN
  closed, so `relay_close` / `relay_open` / `str_on` / `str_off` switch one output at a
  time (never both) and watch IN; `relay_close` also waits for the block to land. IN keeps its pull-up, so a slipped block reads *open*. Only the
  "closed" checks prove contact, and the "open" checks sit between them.
- **Hand-held harness.** After boot each unit plays a "ready" tone and waits (45s, re-prompting
  every 10s) for the harness. The White waits for the box first, plays "got it", then "ready"
  again for the block. Contact is a steady level for 300ms: the blaQ's pull-up, or the White's
  IN pulled closed by the relay. A failed attempt plays a "re-apply" tone and
  retries, up to 3 attempts. Only the last attempt's results are reported.
- **Report contract.** `KTEST <name> <PASS|FAIL|INFO> <detail>` lines between
  `KTEST BEGIN format=N fw=... mac=... model=GDOv2-?` / `KTEST END <verdict>`, re-printed every
  3s, with `KTEST STATUS <text>` progress lines. Prompts contain "waiting for harness" or
  "re-apply", and cli-flash-tool keys its "APPLY HARNESS" banner off those words.
  `REPORT_FORMAT` in `selftest_base.cpp` must match `SelfTestReport::FORMAT` in cli-flash-tool.
  Change both together, and bump it when the shape or meaning of a line changes.
- The LEDs and buzzer can't check themselves: after the tests it loops blue LED → white
  warning LEDs → beep for the operator to confirm.

## Firmware Update Entity (issue #156)

Every stock build in `.github/workflows/build.yml` publishes an OTA manifest for its model (the
`selftest-*` slugs don't). A matrix entry with `update: true` also puts a Home Assistant "Firmware"
update entity from `packages/firmware-update.yaml` in the release image. **`update` is `false` for
every model for now**: on the bench, installs from S3 stalled after a few KB, and a failed check
blinks the status LED as an error until a later check succeeds. With `update: true`, CI compiles
through a generated wrapper (`ci-release-<config>.yaml`: the top-level config plus that package). The top-level configs
never include it, because Device Builder adopts them as packages, and an adopted device must not
offer to replace itself with stock firmware.

- Each entity polls `https://install.konnected.io/manifests/ota/<slug>.json` (`<slug>-dev.json`
  from `dev`). These are separate from the installer manifests: the White and Wi-Fi alarm-panel
  installer manifests combine two models under one `"a / b"` version, which a device would never
  match. The URLs are compiled into devices in the field, so never rename them.
- The device offers an update whenever the manifest `version` differs from its `project_version`,
  so bump `project_version` for any change to a model's release image. It picks the build whose
  `chipFamily` equals its compiled `ESPHOME_VARIANT`, and CI reads the variant from the build.
- ESP8266 models get a manifest but must never set `update: true`: ESPHome can't verify TLS
  certificates there.
- `scripts/update-espwebtools-manifests.rb` writes both kinds. `test/unit/espwebtools_manifest/`
  pins the `ota` block and that the installer manifests stay byte-identical.

### Component Pattern
Each component subfolder follows ESPHome's component structure:
- `__init__.py` - Python code for YAML schema validation and C++ code generation
- `.h/.cpp` files - C++ implementation for ESP32/ESP8266

### External Dependencies
The secplus_gdo component requires:
```yaml
esphome:
  platformio_options:
    lib_deps:
      - https://github.com/konnected-io/gdolib#v1.4.0
```

## Key Substitution Variables

Common variables used across configs:
- `name` - Device hostname (lowercase, hyphens only)
- `friendly_name` - Human-readable device name
- `project_name` / `project_version` - Identifies firmware variant
- `sensor_debounce_time` - Default sensor debounce (typically 200ms)
- GPIO pin mappings vary by device model

## Local Development

To use local component changes instead of remote GitHub packages:
```yaml
external_components:
  - source:
      type: local
      path: components
    components: [ secplus_gdo ]
```

Comment out the corresponding remote `external_components` reference when testing local changes.

## Tests

**Policy: every bug fix and every new feature comes with a test.**

- **Bug fix:** the test must fail on the code before the fix and pass with it. Run it both ways
  and say so in the PR. A test that was never seen failing doesn't prove the fix.
- **Feature:** test the behavior it adds, plus any existing behavior it must keep. Example: #158
  fixed dropped door-state publishes and also pinned the MQTT travel throttling the old guard
  existed for.
- **Not unit-testable** (UART timing, RF, a physical sensor): write the bench procedure in the PR
  and put reusable tooling in `test/bench/`.
- **YAML-only change:** `esphome config` + `esphome compile` of each affected top-level config.

### Host-side unit tests (`test/unit/`)

One directory per suite, each with a `Makefile` whose default target builds and runs it.
CI (`.github/workflows/unit-tests.yml`) runs every `test/unit/*/` on PRs touching
`components/` or `test/unit/`. A new suite needs no workflow change.

```bash
make -C test/unit/secplus_gdo_cover                     # run one suite
make -C test/unit/secplus_gdo_cover COVER_DIR=/tmp/old  # run it against another copy of the code
```

How a suite works (`secplus_gdo_cover` is the model to copy):

- It compiles the **real** component `.cpp` against stubs in `stubs/`. Those are minimal stand-ins
  for `esphome/core/*.h`, `esphome/components/<x>/<x>.h` and gdolib's `gdo.h`, so it needs no
  ESP-IDF or hardware. Stub only what the code under test uses. Keep the names and signatures the
  real ones have, and gdolib's enum values. A real API change is caught by `esphome compile`, not
  by the stubs.
- Stubs record side effects for assertions. `Cover::publish_state()` appends to `published` (what
  the API/MQTT/web clients would see). `Component::set_timeout()` stores the callback until the
  test calls `fire_timeout(name)`. `fake_gdo.cpp` counts commands sent and serves a status the
  test sets.
- Build the suite once per compile-time variant that changes behavior. The cover suite builds with
  and without `-DUSE_MQTT`, because `packages/konnected-cloud.yaml` adds `mqtt:` to every
  app-provisioned unit.
- Prove a bug fix red-then-green by extracting the unfixed code and pointing the suite at it:
  `git archive <old-rev> components | tar -x -C /tmp/old` then
  `make ... COVER_DIR=/tmp/old/components/secplus_gdo/cover BUILD=/tmp/old-build`.
- Build locally with Apple clang (`c++`). Homebrew `g++-15` can't find the macOS SDK headers. CI
  uses `g++` on Ubuntu. The Makefile passes `-Wno-inconsistent-missing-override` because the
  component's `control()` lacks `override` (clang warns, gcc doesn't).

### Bench tools (`test/bench/`)

- `cover_watch.py <ip> [--expect open|closed]` follows the cover over the native API, as Home
  Assistant would. It reconnects through reboots and prints a VERDICT 10s after `Synced` turns on.
  It also counts cover updates per move: 2 per move with `mqtt:`, about 2 a second without. Run it
  with ESPHome's Python, which has `aioesphomeapi`:
  `"$(brew --prefix esphome)/libexec/bin/python" test/bench/cover_watch.py <ip>`.
- `close_cycle.py <ip> [--cycles N] [--fault ...] [--expect-revert]` closes the door from the API
  N times, as an app close (optimistic CLOSING, pre-close warning, close watchdog). It logs each
  cover state and motor change against time since the close, and flags `FALSE-OPEN`: the cover
  read Open during a close that ended CLOSED (issue #166). `--fault` needs gdolib built with
  `gdolib-bench-faults.patch` (header in the patch says how). It can lose the CLOSING update,
  lose CLOSING and the motor frame, or swallow the close so the opener "refuses" it.
- `update_watch.py <ip> [--install]` follows the firmware update entity over the native API,
  presses Install when an update is offered, follows the download through the reboot, and prints
  a VERDICT. For an install with no release, serve a manifest the script wrote (`ota.path` → a local
  `.ota.bin`) with `python3 -m http.server`, and build with `update_manifest_url` pointing at it.
- gdolib measures `close_ms` once (CLOSING → CLOSED, only while it is 0) and keeps it until
  "Reset door timings". A unit moved between openers can hold a stale value: 06ef94 had
  5587ms for a door that measures 11854ms. On that Sec+2.0 opener, a close takes ~1.2s from
  command to CLOSING, ~2.5s to motor ON, and 13.0s to CLOSED.
- To get `USE_MQTT` in a bench build without a broker, add
  `mqtt: {broker: 127.0.0.1, discovery: false, reboot_timeout: 0s}`. `reboot_timeout: 0s` is
  required: the default 15min reboots a unit that can't reach its broker.
- Bench configs built off the top-level template must declare gdolib themselves
  (`esp32: framework: components: [{name: gdolib, source: ..., ref: v1.4.0}]`). The packages
  don't, and the build fails with `gdo.h: No such file or directory`.
- ESPHome 2026.x logs cover publishes (`'Garage Door' >>`) at VERBOSE. Use `logger: level: VERBOSE`,
  `initial_level: DEBUG` and `logs: {cover: VERBOSE}` to see them without the rest of VERBOSE.

## Device Web UI (`web/gdo-blaq/`)

Custom frontend for the ESPHome internal web server (`web_server: version: 2`), replacing the
stock `https://oi.esphome.io/v2/www.js`. Plain JS/CSS, no framework, no build step:

- `www.js` — the entire app (renders into its own root; hides the stock `<esp-app>` element)
- `www.css` — design tokens + components; dark theme default, light via `data-theme`
- `mockup.html` — dev harness with a simulated device (see below)
- `logo-icon.svg` — brand asset, inlined verbatim into `www.js` (keep in sync if it changes)

Production: the device's HTML shell loads the JS/CSS from the CDN URLs set by the `web_ui_base`
substitution in `garage-door-GDOv2-Q.yaml`. Deploy with:

```bash
scripts/deploy-web-ui.sh --dry-run                  # show what would change
scripts/deploy-web-ui.sh --version vN               # publish (prompts before uploading)
```

Always pass `--version`: the default is `v1`, and snapshots are immutable, so a bare run just
fails the conflict check. Use the next unused dir (`aws s3 ls s3://app.konnected.io/esp/gdo-blaq/`
to see what's taken — v5 is current as of 2026-11-04).

**Use the default AWS profile.** The `app.konnected.io` bucket lives in account
`652695076726`, which is what an unset `AWS_PROFILE` resolves to. The
`konnected-production-*` profiles are a *different* account (`684083964462`) and can read
the bucket but not write it — so `--dry-run` passes and the real run then dies on the very
first `PutObject` with `AccessDenied` (nothing partial gets written; the snapshot upload is
the first step). Symptom to recognize:

```
An error occurred (AccessDenied) ... User: arn:aws:iam::684083964462:user/nate
is not authorized to perform: s3:PutObject on .../esp/gdo-blaq/v4/www.js
```

Assets live in the `app.konnected.io` S3 bucket behind CloudFront, scoped by platform and
model so other product UIs can share the bucket:

- `https://app.konnected.io/esp/gdo-blaq/www.js` — rolling latest, `max-age=300`, invalidated
  on every deploy. This is what firmware points at, so UI fixes ship without reflashing.
- `https://app.konnected.io/esp/gdo-blaq/<version>/www.js` — immutable snapshot,
  `max-age=31536000`. Point `web_ui_base` here to freeze the UI with a firmware build.

Each deploy writes both. The script refuses to overwrite an existing snapshot whose content
differs (bump `--version`, or `--force`), then verifies the live bytes against local. Do not
pre-gzip — CloudFront compresses on the fly (brotli/gzip).

### Run / develop locally

```bash
cd web/gdo-blaq && python3 -m http.server 8765
# open http://127.0.0.1:8765/mockup.html  (file:// also works)
```

`mockup.html` stubs the device entirely — fake `EventSource` replaying a real GDOv2-Q entity
snapshot, fake `fetch` handling the REST action endpoints with a simulated door/light/lock —
then loads the local `www.js`/`www.css` relatively. Edit either file and reload. A "SIM" panel
(bottom-right) triggers motion/obstruction pulses, error logs, and connection drops. Set
`EMIT_INTERMEDIATE = false` in `mockup.html` for hardware-faithful cover events (the real
firmware only broadcasts on operation change, not intermediate positions).

To test against a live device, load the page at `http://<device-ip>/` and inject the local
build from the browser console (the stock UI stays hidden via CSS):

```js
const l = Object.assign(document.createElement("link"),
  { rel: "stylesheet", href: "http://127.0.0.1:8765/www.css" });
l.setAttribute("data-gdo-css", "");
document.head.appendChild(l);
document.body.appendChild(Object.assign(document.createElement("script"),
  { src: "http://127.0.0.1:8765/www.js" }));
```

### ESPHome web server API facts the UI depends on

- **Entity identity is `name_id || id`, never `id` alone.** Both spell
  `"{domain}/{Display Name}"`: ESPHome 2026.1.3–2026.7.x send `name_id` alongside a
  legacy `id` (`"{domain}-{object_id}"`), and **2026.8.0 drops `name_id` and makes `id`
  itself the name form** (see `openapi/migration-guide.md`). Reading `id` alone silently
  breaks every object_id lookup on 2026.8 — issue #131: the safety strip and Device card
  render empty while anything found by domain scan still works. `www.js` stores entities
  under `name_id || id` and indexes them by the object_id slug it recomputes from the
  display name (lowercase; anything outside `[a-z0-9_-]` → `_`, matching ESPHome's
  `to_sanitized_char(to_snake_case_char(c))`). Action URLs come from the same pair
  (`"cover/Garage Door"` → `POST /cover/Garage%20Door/open`).
  `mockup.html` has a `WIRE` constant to replay either format — check both after
  touching entity lookup.
- **Incremental `state` broadcasts are slim payloads** — no `domain`/`name`/`entity_category`
  (only the connect replay has them). Always merge into stored entities, never replace.
- **The connect replay can drop events** (small deferred queue, worse with multiple SSE
  clients) and the stream advertises `retry: 30000`. `www.js` runs short second-connection
  "backfill sweeps" after connect to adopt missed entities.
- Cover state is only broadcast on operation change (IDLE↔OPENING/CLOSING), so position
  jumps rather than streaming during travel.
- **A `binary_sensor` has no "unknown" on the wire.** `binary_sensor_json_()` serializes
  `obj->state` unconditionally, so "never published" and "OFF" are identical bytes.
  Numeric `sensor`s *do* carry it (state `"NA"`, value `null` from NaN), and so do `number`s.

### Availability rules the UI applies

Two separate reasons a value may not be showable, handled differently in `www.js`:

- **Unknown** → dim + disable (`.is-unknown`, `[data-unsynced]`). Everything the opener
  owns (door, light, lock, obstruction, motor, wall button, cycles) holds a constructor
  default until the Security+ handshake lands, and the firmware *silently drops* commands
  until then — `GDODoor` / `GDOLight` / `GDOLock` `control()` return early while `!synced_`.
  Because binary sensors can't express unknown (above), the `synced` binary sensor is the
  only trustworthy signal. It is set once by `gdo_sync_task` and republished on each failed
  re-sync attempt; the Settings card deliberately stays live, since the protocol select and
  Re-sync are how you recover.
- **Unsupported** → hide outright. Security+ 1.0 wall-panel frames carry only door, light,
  lock, obstruction and wall button (gdolib `decode_v1_packet`). Motion, motor, openings
  and learn mode are Security+ 2.0-only and hard-gated in gdolib (`update_motion_state`
  bails on non-v2; `gdo_activate_learn` returns `ESP_ERR_NOT_SUPPORTED`). Detected from
  the protocol `select` value (`security+1.0`, `security+1.0 with smart panel`).
- **Motion sensor presence** is optional hardware with no discovery mechanism — an opener
  without one just never sends a motion frame, which is indistinguishable from "clear".
  The UI shows the tile only after motion has been reported once, and remembers that per
  device in `localStorage` under `konnected-gdo-motion:<device_id>`.

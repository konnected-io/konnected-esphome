"""Factory / RMA hardware self-test for Konnected garage door openers.

Exercises the hardware that differs from unit to unit and prints a
machine-readable report over the USB serial log for a host tool
(cli-flash-tool) to parse. One component, one model per firmware:

  model: GDOv2-Q  (GDO blaQ, the default) -- Security+ bus loopback + WiFi.
                  See garage-door-GDOv2-Q-selftest.yaml for the fixture.
  model: GDOv2-S  (GDO White) -- range sensor, DOOR relay, INPUT, STR output
                  + WiFi. See garage-door-GDOv2-S-selftest.yaml.
"""

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import sensor, wifi
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TRIGGER_ID

DEPENDENCIES = ["wifi"]

CONF_MODEL = "model"
CONF_TX_PIN = "tx_pin"
CONF_RX_PIN = "rx_pin"
CONF_INPUT_PIN = "input_pin"
CONF_RELAY_PIN = "relay_pin"
CONF_STR_PIN = "str_pin"
CONF_RANGE_SENSOR = "range_sensor"
CONF_RANGE_EXPECTED_MM = "range_expected_mm"
CONF_RANGE_TOLERANCE_MM = "range_tolerance_mm"
CONF_RANGE_MAX_SPREAD_MM = "range_max_spread_mm"
CONF_RANGE_TIMEOUT = "range_timeout"
CONF_MIN_RSSI = "min_rssi"
CONF_REPORT_INTERVAL = "report_interval"
CONF_CONTACT_TIMEOUT = "contact_timeout"
CONF_MAX_ATTEMPTS = "max_attempts"
CONF_REPORT_UART0 = "report_uart0"
CONF_ON_WAITING_FOR_CONTACT = "on_waiting_for_contact"
CONF_ON_WAITING_FOR_TARGET = "on_waiting_for_target"
CONF_ON_TARGET_FOUND = "on_target_found"

MODEL_BLAQ = "GDOv2-Q"
MODEL_WHITE = "GDOv2-S"

gdo_selftest_ns = cg.esphome_ns.namespace("gdo_selftest")
SelfTestBase = gdo_selftest_ns.class_("SelfTestBase", cg.Component)
GDOSelfTest = gdo_selftest_ns.class_("GDOSelfTest", SelfTestBase)
GDOWhiteSelfTest = gdo_selftest_ns.class_("GDOWhiteSelfTest", SelfTestBase)
WaitingForContactTrigger = gdo_selftest_ns.class_(
    "WaitingForContactTrigger", automation.Trigger.template(cg.uint8)
)
WaitingForTargetTrigger = gdo_selftest_ns.class_(
    "WaitingForTargetTrigger", automation.Trigger.template()
)
TargetFoundTrigger = gdo_selftest_ns.class_(
    "TargetFoundTrigger", automation.Trigger.template()
)


def _trigger(trigger_class):
    return automation.validate_automation(
        {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(trigger_class)}
    )


COMMON_SCHEMA = cv.Schema(
    {
        # Lenient on-device floor; the host tool can enforce a stricter,
        # site-specific threshold from the reported scan results.
        cv.Optional(CONF_MIN_RSSI, default=-80): cv.int_range(min=-100, max=0),
        cv.Optional(
            CONF_REPORT_INTERVAL, default="3s"
        ): cv.positive_time_period_milliseconds,
        # How long to wait for the test harness to make contact, per attempt.
        cv.Optional(
            CONF_CONTACT_TIMEOUT, default="45s"
        ): cv.positive_time_period_milliseconds,
        # Harness test attempts before failing, so a slipping hand-held
        # harness gets re-applied rather than failing a good unit.
        cv.Optional(CONF_MAX_ATTEMPTS, default=3): cv.int_range(min=1, max=10),
        # Also print the KTEST lines on UART0 (TX GPIO43), for boards whose
        # USB port is a USB-serial bridge rather than the S3's native USB.
        cv.Optional(CONF_REPORT_UART0, default=False): cv.boolean,
        # Fires when the unit starts waiting for the harness (variable
        # `attempt`, 1 = first time / ready), and every 10s while it waits.
        cv.Optional(CONF_ON_WAITING_FOR_CONTACT): _trigger(WaitingForContactTrigger),
    }
).extend(cv.COMPONENT_SCHEMA)

BLAQ_SCHEMA = COMMON_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(GDOSelfTest),
        cv.Required(CONF_TX_PIN): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_RX_PIN): pins.internal_gpio_input_pin_number,
    }
)

WHITE_SCHEMA = COMMON_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(GDOWhiteSelfTest),
        # The INPUT terminal; used with its pull-up, like the stock firmware.
        cv.Required(CONF_INPUT_PIN): pins.internal_gpio_input_pullup_pin_schema,
        cv.Required(CONF_RELAY_PIN): pins.internal_gpio_output_pin_schema,
        cv.Required(CONF_STR_PIN): pins.internal_gpio_output_pin_schema,
        # The VL53L0X sensor (a component as well as a sensor).
        cv.Required(CONF_RANGE_SENSOR): cv.use_id(sensor.Sensor),
        # Height of the range box above the unit, as the sensor reads it.
        cv.Optional(CONF_RANGE_EXPECTED_MM, default=140): cv.int_range(
            min=30, max=2000
        ),
        # Median of the window must be within this of the expected distance...
        cv.Optional(CONF_RANGE_TOLERANCE_MM, default=5): cv.int_range(
            min=1, max=500
        ),
        # ...and the window's readings within this of each other.
        cv.Optional(CONF_RANGE_MAX_SPREAD_MM, default=5): cv.int_range(
            min=1, max=500
        ),
        cv.Optional(
            CONF_RANGE_TIMEOUT, default="45s"
        ): cv.positive_time_period_milliseconds,
        # Fires when the unit starts waiting for the range box, and every 10s
        # while it waits.
        cv.Optional(CONF_ON_WAITING_FOR_TARGET): _trigger(WaitingForTargetTrigger),
        # Fires once the range test passes.
        cv.Optional(CONF_ON_TARGET_FOUND): _trigger(TargetFoundTrigger),
    }
)

CONFIG_SCHEMA = cv.typed_schema(
    {MODEL_BLAQ: BLAQ_SCHEMA, MODEL_WHITE: WHITE_SCHEMA},
    key=CONF_MODEL,
    default_type=MODEL_BLAQ,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_model(config[CONF_MODEL]))
    cg.add(var.set_min_rssi(config[CONF_MIN_RSSI]))
    cg.add(var.set_report_interval(config[CONF_REPORT_INTERVAL]))
    cg.add(var.set_contact_timeout(config[CONF_CONTACT_TIMEOUT]))
    cg.add(var.set_max_attempts(config[CONF_MAX_ATTEMPTS]))
    cg.add(var.set_report_uart0(config[CONF_REPORT_UART0]))

    if config[CONF_MODEL] == MODEL_BLAQ:
        cg.add(var.set_pins(config[CONF_TX_PIN], config[CONF_RX_PIN]))
    else:
        cg.add(var.set_input_pin(await cg.gpio_pin_expression(config[CONF_INPUT_PIN])))
        cg.add(var.set_relay_pin(await cg.gpio_pin_expression(config[CONF_RELAY_PIN])))
        cg.add(var.set_str_pin(await cg.gpio_pin_expression(config[CONF_STR_PIN])))
        range_sensor = await cg.get_variable(config[CONF_RANGE_SENSOR])
        cg.add(var.set_range_sensor(range_sensor, range_sensor))
        cg.add(var.set_range_expected_mm(config[CONF_RANGE_EXPECTED_MM]))
        cg.add(var.set_range_tolerance_mm(config[CONF_RANGE_TOLERANCE_MM]))
        cg.add(var.set_range_max_spread_mm(config[CONF_RANGE_MAX_SPREAD_MM]))
        cg.add(var.set_range_timeout(config[CONF_RANGE_TIMEOUT]))
        for conf in config.get(CONF_ON_WAITING_FOR_TARGET, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
            await automation.build_automation(trigger, [], conf)
        for conf in config.get(CONF_ON_TARGET_FOUND, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
            await automation.build_automation(trigger, [], conf)

    for conf in config.get(CONF_ON_WAITING_FOR_CONTACT, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [(cg.uint8, "attempt")], conf)
    wifi.request_wifi_scan_results()

"""Sensor platform: knob_pcnt.

The JC3636F118 knob is not a quadrature encoder: each detent gives one low
pulse on one line when turned one way and on the other line when turned the
other way. Two hardware pulse counters (as the factory firmware does) count
falling edges; the sensor publishes the running count (up minus down).
"""
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation, pins
from esphome.components import sensor
from esphome.components.esp32 import include_builtin_idf_component
from esphome.const import CONF_TRIGGER_ID, STATE_CLASS_MEASUREMENT

CODEOWNERS = []
DEPENDENCIES = ["esp32"]

CONF_PIN_UP = "pin_up"
CONF_PIN_DOWN = "pin_down"
CONF_GLITCH_FILTER = "glitch_filter"
CONF_ON_CLOCKWISE = "on_clockwise"
CONF_ON_ANTICLOCKWISE = "on_anticlockwise"

knob_pcnt_ns = cg.esphome_ns.namespace("knob_pcnt")
KnobPcnt = knob_pcnt_ns.class_("KnobPcnt", sensor.Sensor, cg.Component)
ClockwiseTrigger = knob_pcnt_ns.class_(
    "ClockwiseTrigger", automation.Trigger.template()
)
AnticlockwiseTrigger = knob_pcnt_ns.class_(
    "AnticlockwiseTrigger", automation.Trigger.template()
)

CONFIG_SCHEMA = (
    sensor.sensor_schema(
        KnobPcnt,
        unit_of_measurement="steps",
        icon="mdi:rotate-right",
        accuracy_decimals=0,
        state_class=STATE_CLASS_MEASUREMENT,
    )
    .extend(
        {
            cv.Required(CONF_PIN_UP): pins.internal_gpio_input_pin_number,
            cv.Required(CONF_PIN_DOWN): pins.internal_gpio_input_pin_number,
            # PCNT glitch filter; hardware maximum is about 12.7 us.
            cv.Optional(
                CONF_GLITCH_FILTER, default="10us"
            ): cv.All(
                cv.positive_time_period_nanoseconds,
                cv.Range(max=cv.TimePeriod(nanoseconds=12700)),
            ),
            # Same triggers as rotary_encoder: once per detent ("up" line =
            # clockwise).
            cv.Optional(CONF_ON_CLOCKWISE): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ClockwiseTrigger)}
            ),
            cv.Optional(CONF_ON_ANTICLOCKWISE): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(
                        AnticlockwiseTrigger
                    )
                }
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    include_builtin_idf_component("esp_driver_pcnt")
    var = await sensor.new_sensor(config)
    await cg.register_component(var, config)
    cg.add(var.set_pins(config[CONF_PIN_UP], config[CONF_PIN_DOWN]))
    cg.add(var.set_glitch_ns(config[CONF_GLITCH_FILTER].total_nanoseconds))
    for conf in config.get(CONF_ON_CLOCKWISE, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)
    for conf in config.get(CONF_ON_ANTICLOCKWISE, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)

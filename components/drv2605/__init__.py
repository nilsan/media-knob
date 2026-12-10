"""TI DRV2605/DRV2605L haptic driver (I2C, esp-idf and Arduino)."""

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.const import CONF_ENABLE_PIN, CONF_ID, CONF_LEVEL

DEPENDENCIES = ["i2c"]

CONF_ACTUATOR = "actuator"
CONF_LIBRARY = "library"
CONF_RATED_VOLTAGE = "rated_voltage"
CONF_OVERDRIVE_CLAMP = "overdrive_clamp"
CONF_LRA_FREQUENCY = "lra_frequency"
CONF_AUTO_CALIBRATE = "auto_calibrate"
CONF_CALIBRATION = "calibration"
CONF_COMPENSATION = "compensation"
CONF_BACK_EMF = "back_emf"
CONF_BACK_EMF_GAIN = "back_emf_gain"
CONF_EFFECT = "effect"
CONF_EFFECTS = "effects"
CONF_WAIT = "wait"

drv2605_ns = cg.esphome_ns.namespace("drv2605")
DRV2605Component = drv2605_ns.class_("DRV2605Component", cg.Component, i2c.I2CDevice)
Actuator = cg.global_ns.namespace("drv2605_logic").enum("Actuator", is_class=True)
ACTUATORS = {"erm": Actuator.ERM, "lra": Actuator.LRA}

PlayAction = drv2605_ns.class_("PlayAction", automation.Action, cg.Parented.template(DRV2605Component))
PlaySequenceAction = drv2605_ns.class_(
    "PlaySequenceAction", automation.Action, cg.Parented.template(DRV2605Component)
)
StopAction = drv2605_ns.class_("StopAction", automation.Action, cg.Parented.template(DRV2605Component))
SetRtpAction = drv2605_ns.class_("SetRtpAction", automation.Action, cg.Parented.template(DRV2605Component))
CalibrateAction = drv2605_ns.class_(
    "CalibrateAction", automation.Action, cg.Parented.template(DRV2605Component)
)

LRA_LIBRARY = 6


def _validate(config):
    lra = config[CONF_ACTUATOR] == "lra"
    if CONF_LIBRARY not in config:
        config[CONF_LIBRARY] = LRA_LIBRARY if lra else 1
    lib = config[CONF_LIBRARY]
    if lra and lib != LRA_LIBRARY:
        raise cv.Invalid("LRA actuators use library 6", path=[CONF_LIBRARY])
    if not lra and lib == LRA_LIBRARY:
        raise cv.Invalid("Library 6 is for LRAs; ERMs use 1-5 or 7", path=[CONF_LIBRARY])
    if CONF_LRA_FREQUENCY in config and not lra:
        raise cv.Invalid("lra_frequency only applies to actuator: lra", path=[CONF_LRA_FREQUENCY])
    if config[CONF_AUTO_CALIBRATE]:
        if CONF_CALIBRATION in config:
            raise cv.Invalid("Use either auto_calibrate or calibration, not both")
        for key in (CONF_RATED_VOLTAGE, CONF_OVERDRIVE_CLAMP):
            if key not in config:
                raise cv.Invalid(f"auto_calibrate needs {key} (the calibration scales to it)", path=[key])
    return config


CALIBRATION_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_COMPENSATION): cv.hex_uint8_t,
        cv.Required(CONF_BACK_EMF): cv.hex_uint8_t,
        cv.Required(CONF_BACK_EMF_GAIN): cv.int_range(min=0, max=3),
    }
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(DRV2605Component),
            cv.Optional(CONF_ENABLE_PIN): pins.gpio_output_pin_schema,
            cv.Required(CONF_ACTUATOR): cv.enum(ACTUATORS, lower=True),
            cv.Optional(CONF_LIBRARY): cv.int_range(min=1, max=7),
            cv.Optional(CONF_RATED_VOLTAGE): cv.All(cv.voltage, cv.Range(min=0.5, max=5.4)),
            cv.Optional(CONF_OVERDRIVE_CLAMP): cv.All(cv.voltage, cv.Range(min=0.5, max=5.4)),
            cv.Optional(CONF_LRA_FREQUENCY): cv.All(cv.frequency, cv.Range(min=50, max=500)),
            cv.Optional(CONF_AUTO_CALIBRATE, default=False): cv.boolean,
            cv.Optional(CONF_CALIBRATION): CALIBRATION_SCHEMA,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(i2c.i2c_device_schema(0x5A)),
    _validate,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await i2c.register_i2c_device(var, config)
    if CONF_ENABLE_PIN in config:
        cg.add(var.set_enable_pin(await cg.gpio_pin_expression(config[CONF_ENABLE_PIN])))
    cg.add(var.set_actuator(config[CONF_ACTUATOR]))
    cg.add(var.set_library(config[CONF_LIBRARY]))
    if CONF_RATED_VOLTAGE in config:
        cg.add(var.set_rated_voltage(config[CONF_RATED_VOLTAGE]))
    if CONF_OVERDRIVE_CLAMP in config:
        cg.add(var.set_overdrive_clamp(config[CONF_OVERDRIVE_CLAMP]))
    if CONF_LRA_FREQUENCY in config:
        cg.add(var.set_lra_frequency(config[CONF_LRA_FREQUENCY]))
    cg.add(var.set_auto_calibrate(config[CONF_AUTO_CALIBRATE]))
    if cal := config.get(CONF_CALIBRATION):
        cg.add(var.set_calibration(cal[CONF_COMPENSATION], cal[CONF_BACK_EMF], cal[CONF_BACK_EMF_GAIN]))


PARENT_SCHEMA = cv.Schema({cv.GenerateID(): cv.use_id(DRV2605Component)})


@automation.register_action(
    "drv2605.play",
    PlayAction,
    cv.maybe_simple_value(
        PARENT_SCHEMA.extend({cv.Required(CONF_EFFECT): cv.templatable(cv.int_range(min=1, max=123))}),
        key=CONF_EFFECT,
    ),
    synchronous=True,
)
async def play_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_effect(await cg.templatable(config[CONF_EFFECT], args, cg.uint8)))
    return var


def _seq_item(value):
    if isinstance(value, dict):
        return cv.Schema({cv.Required(CONF_WAIT): cv.All(cv.positive_time_period_milliseconds,
                                                         cv.Range(max=cv.TimePeriod(milliseconds=10160)))})(value)
    return cv.int_range(min=1, max=123)(value)


@automation.register_action(
    "drv2605.play_sequence",
    PlaySequenceAction,
    PARENT_SCHEMA.extend(
        {cv.Required(CONF_EFFECTS): cv.All(cv.ensure_list(_seq_item), cv.Length(min=1, max=8))}
    ),
    synchronous=True,
)
async def play_sequence_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    for item in config[CONF_EFFECTS]:
        if isinstance(item, dict):
            cg.add(var.add_wait(item[CONF_WAIT].total_milliseconds))
        else:
            cg.add(var.add_effect(item))
    return var


@automation.register_action(
    "drv2605.set_rtp",
    SetRtpAction,
    cv.maybe_simple_value(
        PARENT_SCHEMA.extend({cv.Required(CONF_LEVEL): cv.templatable(cv.percentage)}),
        key=CONF_LEVEL,
    ),
    synchronous=True,
)
async def set_rtp_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_level(await cg.templatable(config[CONF_LEVEL], args, cg.float_)))
    return var


@automation.register_action(
    "drv2605.stop", StopAction, automation.maybe_simple_id(PARENT_SCHEMA), synchronous=True
)
async def stop_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action(
    "drv2605.calibrate", CalibrateAction, automation.maybe_simple_id(PARENT_SCHEMA), synchronous=True
)
async def calibrate_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var

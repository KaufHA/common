from esphome import pins
import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_CURRENT,
    CONF_CURRENT_RESISTOR,
    CONF_ID,
    CONF_MODEL,
    CONF_POWER,
    CONF_SEL_PIN,
    CONF_VOLTAGE,
    CONF_VOLTAGE_DIVIDER,
    DEVICE_CLASS_CURRENT,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_VOLTAGE,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_AMPERE,
    UNIT_VOLT,
    UNIT_WATT,
    UNIT_WATT_HOURS,
)
from esphome.types import ConfigType

kauf_hlw8012_ns = cg.esphome_ns.namespace("kauf_hlw8012")
Kauf_HLW8012Component = kauf_hlw8012_ns.class_("Kauf_HLW8012Component", cg.PollingComponent)
HLW8012SensorModels = kauf_hlw8012_ns.enum("HLW8012SensorModels")

MODELS = HLW8012SensorModels.options(
    "HLW8012", "CSE7759", "BL0937", prefix="HLW8012_SENSOR_MODEL_"
)

CONF_CF1_PIN = "cf1_pin"
CONF_CF_PIN = "cf_pin"
CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(Kauf_HLW8012Component),
        cv.Required(CONF_SEL_PIN): pins.gpio_output_pin_schema,
        cv.Required(CONF_CF_PIN): cv.All(pins.internal_gpio_input_pullup_pin_schema),
        cv.Required(CONF_CF1_PIN): cv.All(pins.internal_gpio_input_pullup_pin_schema),
        cv.Optional(CONF_VOLTAGE): sensor.sensor_schema(
            unit_of_measurement=UNIT_VOLT,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_VOLTAGE,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_CURRENT): sensor.sensor_schema(
            unit_of_measurement=UNIT_AMPERE,
            accuracy_decimals=2,
            device_class=DEVICE_CLASS_CURRENT,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_POWER): sensor.sensor_schema(
            unit_of_measurement=UNIT_WATT,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_POWER,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        # interval-average power for energy integration; see kauf_hlw8012.h
        cv.Optional("average_power"): sensor.sensor_schema(
            unit_of_measurement=UNIT_WATT,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_POWER,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_CURRENT_RESISTOR, default=0.001): cv.resistance,
        cv.Optional(CONF_VOLTAGE_DIVIDER, default=2351): cv.positive_float,
        cv.Optional(CONF_MODEL, default="HLW8012"): cv.enum(MODELS, upper=True),
        # No schema defaults below: the defaults live in kauf_hlw8012.h, and a setter call is only
        # generated when the option is actually set.
        cv.Optional("timeout"): cv.positive_time_period_milliseconds,
        cv.Optional("early_publish_percent"): cv.positive_float,
        cv.Optional("early_publish_percent_min_power"): cv.positive_float,
        cv.Optional("early_publish_absolute"): cv.positive_float,
        cv.Optional("sample_interval"): cv.positive_time_period_milliseconds,
        cv.Optional("confirm_time"): cv.positive_time_period_milliseconds,
        cv.Optional("confirm_samples"): cv.int_range(min=1, max=20),
        cv.Optional("confirm_tolerance"): cv.positive_float,
        cv.Optional("cf1_settle"): cv.positive_time_period_milliseconds,
        cv.Optional("early_publish_min_interval"): cv.positive_time_period_milliseconds,
        cv.Optional("debug"): cv.boolean,
    }
).extend(cv.polling_component_schema("60s"))


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_KAUF_HLW8012")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    await cg.add_pin(var.set_sel_pin, config[CONF_SEL_PIN])
    await cg.add_pin(var.set_cf_pin, config[CONF_CF_PIN])
    await cg.add_pin(var.set_cf1_pin, config[CONF_CF1_PIN])

    sensors = sensor.sub_sensors(config)
    await sensors(CONF_VOLTAGE, var.set_voltage_sensor)
    await sensors(CONF_CURRENT, var.set_current_sensor)
    await sensors(CONF_POWER, var.set_power_sensor)
    await sensors("average_power", var.set_average_power_sensor)

    cg.add_optional(var.set_early_publish_percent, config.get("early_publish_percent"))
    cg.add_optional(var.set_early_publish_percent_min_power, config.get("early_publish_percent_min_power"))
    cg.add_optional(var.set_early_publish_absolute, config.get("early_publish_absolute"))

    cg.add(var.set_current_resistor(config[CONF_CURRENT_RESISTOR]))
    cg.add(var.set_voltage_divider(config[CONF_VOLTAGE_DIVIDER]))
    cg.add(var.set_sensor_model(config[CONF_MODEL]))

    cg.add_optional(var.set_timeout, config.get("timeout"))
    cg.add_optional(var.set_sample_interval, config.get("sample_interval"))
    cg.add_optional(var.set_confirm_time, config.get("confirm_time"))
    cg.add_optional(var.set_confirm_samples, config.get("confirm_samples"))
    cg.add_optional(var.set_confirm_tolerance, config.get("confirm_tolerance"))
    cg.add_optional(var.set_cf1_settle, config.get("cf1_settle"))
    cg.add_optional(var.set_min_interval, config.get("early_publish_min_interval"))
    # debug logging is compiled in only when asked for, so normal builds carry none of it
    if config.get("debug"):
        cg.add_define("USE_KAUF_HLW8012_DEBUG")

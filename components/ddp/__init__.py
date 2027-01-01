import esphome.codegen as cg
from esphome.config_helpers import filter_source_files_from_platform
import esphome.config_validation as cv
from esphome.components import binary_sensor, light, switch
from esphome.components.light.types import AddressableLightState, LightState
from esphome.const import (
    CONF_ID,
    CONF_LIGHT_ID,
    CONF_NAME,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_LN882X,
    PLATFORM_RTL87XX,
    PlatformFramework,
)
from esphome.core import CORE


def AUTO_LOAD() -> list[str]:
    auto_load = ["binary_sensor", "switch"]
    if CORE.is_esp32:
        auto_load.append("socket")
    return auto_load


DEPENDENCIES = ["network", "light"]
DOMAIN = "ddp"

ddp_ns = cg.esphome_ns.namespace("ddp")
DDPComponent = ddp_ns.class_("DDPComponent", cg.Component)
DDPLightTarget = ddp_ns.class_("DDPLightTarget")
DDPEnabledSwitch = ddp_ns.class_("DDPEnabledSwitch", switch.Switch, cg.Component)

DDP_SCALING = {
    "PIXEL": ddp_ns.DDP_SCALE_PIXEL,
    "STRIP": ddp_ns.DDP_SCALE_STRIP,
    "PACKET": ddp_ns.DDP_SCALE_PACKET,
    "MULTIPLY": ddp_ns.DDP_SCALE_MULTIPLY,
    "NONE": ddp_ns.DDP_NO_SCALING,
}

CONF_LIGHTS = "lights"
CONF_DDP_TIMEOUT = "timeout"
CONF_DDP_DIS_GAMMA = "disable_gamma"
CONF_DDP_SCALING = "brightness_scaling"
CONF_ACTIVE_SENSOR = "active_sensor"
CONF_ENABLED_SWITCH = "enabled_switch"
CONF_STATS_INTERVAL = "stats_interval"


def _consume_ddp_sockets(config):
    if CORE.is_esp32:
        from esphome.components import socket

        socket.consume_sockets(1, "ddp")(config)
    return config


def _normalize_active_sensor(value):
    if value is False:
        return False
    if value is True:
        value = {}
    if CONF_NAME not in value:
        value = {**value, CONF_NAME: "DDP Active"}
    return binary_sensor.binary_sensor_schema(binary_sensor.BinarySensor)(value)


def _normalize_enabled_switch(value):
    if value is False:
        return False
    if value is True:
        value = {}
    if CONF_NAME not in value:
        value = {**value, CONF_NAME: "DDP"}
    return switch.switch_schema(
        DDPEnabledSwitch,
        icon="mdi:lan-connect",
        default_restore_mode="RESTORE_DEFAULT_ON",
    )(value)


DDP_LIGHT_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(DDPLightTarget),
        cv.Required(CONF_LIGHT_ID): cv.use_id(LightState),
        cv.Optional(CONF_DDP_TIMEOUT, default="10s"): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_DDP_DIS_GAMMA, default=True): cv.boolean,
        cv.Optional(CONF_DDP_SCALING, default="NONE"): cv.enum(DDP_SCALING, upper=True),
        cv.Optional(CONF_ACTIVE_SENSOR, default=False): cv.All(
            cv.Any(cv.boolean, cv.Schema({}, extra=cv.ALLOW_EXTRA)),
            _normalize_active_sensor,
        ),
        cv.Optional(CONF_ENABLED_SWITCH, default=False): cv.All(
            cv.Any(cv.boolean, cv.Schema({}, extra=cv.ALLOW_EXTRA)),
            _normalize_enabled_switch,
        ),
    }
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(DDPComponent),
            cv.Optional(
                CONF_STATS_INTERVAL, default="0s"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_LIGHTS, default=[]): cv.ensure_list(DDP_LIGHT_SCHEMA),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(
        [
            PLATFORM_ESP32,
            PLATFORM_ESP8266,
            PLATFORM_BK72XX,
            PLATFORM_LN882X,
            PLATFORM_RTL87XX,
        ]
    ),
    _consume_ddp_sockets,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_stats_interval(config[CONF_STATS_INTERVAL]))

    for light_conf in config[CONF_LIGHTS]:
        target = cg.new_Pvariable(light_conf[CONF_ID])
        full_light_id, light_var = await cg.get_variable_with_full_id(
            light_conf[CONF_LIGHT_ID]
        )
        is_addressable = full_light_id.type.inherits_from(AddressableLightState)

        cg.add(target.set_light(light_var, is_addressable))
        cg.add(target.set_timeout(light_conf[CONF_DDP_TIMEOUT]))
        cg.add(target.set_disable_gamma(light_conf[CONF_DDP_DIS_GAMMA]))
        cg.add(target.set_scaling_mode(light_conf[CONF_DDP_SCALING]))

        if light_conf.get(CONF_ACTIVE_SENSOR):
            sens = await binary_sensor.new_binary_sensor(light_conf[CONF_ACTIVE_SENSOR])
            cg.add(target.set_active_sensor(sens))

        if light_conf.get(CONF_ENABLED_SWITCH):
            sw = await switch.new_switch(light_conf[CONF_ENABLED_SWITCH])
            await cg.register_component(sw, light_conf[CONF_ENABLED_SWITCH])
            cg.add(sw.set_parent(target))

        cg.add(var.add_target(target))


FILTER_SOURCE_FILES = filter_source_files_from_platform(
    {
        "ddp_arduino.cpp": {
            PlatformFramework.ESP8266_ARDUINO,
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "ddp_esp32.cpp": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
        },
    }
)

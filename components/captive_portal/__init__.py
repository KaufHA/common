import logging

import esphome.codegen as cg
from esphome.components import network, web_server_base, web_server_idf, wifi
from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID
from esphome.components.wifi import DOMAIN as WIFI_DOMAIN
import esphome.config_validation as cv
from esphome.const import (
    CONF_AP,
    CONF_COMPRESSION,
    CONF_ID,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_LN882X,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
)
from esphome.core import CORE, coroutine_with_priority
from esphome.coroutine import CoroPriority
import esphome.final_validate as fv
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)
CONF_PRODUCT = "product"  # KAUF

# KAUF
PRODUCT_DEFINE_MAP = {
    "plf10": "KAUF_PRODUCT_PLF10",
    "plf12": "KAUF_PRODUCT_PLF12",
    "bulb": "KAUF_PRODUCT_BULB",
    "srf10": "KAUF_PRODUCT_SRF10",
}


def AUTO_LOAD() -> list[str]:
    auto_load = ["json", "web_server_base", "ota.web_server"]  # KAUF
    if CORE.is_esp32:
        auto_load.append("socket")
    return auto_load


DEPENDENCIES = ["wifi"]
CODEOWNERS = ["@esphome/core"]
DOMAIN = "captive_portal"

captive_portal_ns = cg.esphome_ns.namespace("captive_portal")
CaptivePortal = captive_portal_ns.class_("CaptivePortal", cg.Component)


def _require_plain_http(config: ConfigType) -> ConfigType:
    # Phones check for a captive portal over plain HTTP.
    web_server_idf.require_plain_http(DOMAIN)
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CaptivePortal),
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(
                web_server_base.WebServerBase
            ),
            cv.Optional(CONF_COMPRESSION, default="gzip"): cv.one_of("gzip", "br"),
            cv.Optional(CONF_PRODUCT): cv.one_of(*PRODUCT_DEFINE_MAP, lower=True),  # KAUF
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(
        [
            PLATFORM_ESP32,
            PLATFORM_ESP8266,
            PLATFORM_BK72XX,
            PLATFORM_LN882X,
            PLATFORM_RP2,
            PLATFORM_RTL87XX,
        ]
    ),
    _require_plain_http,
    # The captive portal's DNS server only handles IPv4 sockets.
    network.require_ipv4(DOMAIN),
)


def _final_validate(config: ConfigType) -> None:
    full_config = fv.full_config.get()
    wifi_conf = full_config.get(WIFI_DOMAIN)

    # KAUF
    web_server_conf = full_config.get("web_server") or {}
    ws_product = web_server_conf.get(CONF_PRODUCT)
    cp_product = config.get(CONF_PRODUCT)

    if wifi_conf is None:
        # This shouldn't happen due to DEPENDENCIES = ["wifi"], but check anyway
        raise cv.Invalid("Captive portal requires the wifi component to be configured")

    if CONF_AP not in wifi_conf:
        _LOGGER.warning(
            "Captive portal is enabled but no WiFi AP is configured. "
            "The captive portal will not be accessible. "
            "Add 'ap:' to your WiFi configuration to enable the captive portal."
        )

    web_server_base.consume_captive_dns_sockets(config, DOMAIN)

    # KAUF
    if ws_product is not None and cp_product is not None and ws_product != cp_product:
        raise cv.Invalid(
            f"captive_portal product '{cp_product}' conflicts with web_server product '{ws_product}'."
        )


FINAL_VALIDATE_SCHEMA = _final_validate


@coroutine_with_priority(CoroPriority.CAPTIVE_PORTAL)
async def to_code(config: ConfigType) -> None:
    paren = await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])

    var = cg.new_Pvariable(config[CONF_ID], paren)
    await cg.register_component(var, config)
    cg.add_define("USE_CAPTIVE_PORTAL")
    # The portal reads wifi scan results from the web server task; this makes the
    # wifi component guard them with a lock on multi-threaded platforms.
    wifi.request_wifi_scan_results_lock()

    if config[CONF_COMPRESSION] == "gzip":
        cg.add_define("USE_CAPTIVE_PORTAL_GZIP")

    # KAUF
    if (product := config.get(CONF_PRODUCT)) is not None:
        cg.add_define(PRODUCT_DEFINE_MAP[product])

    web_server_base.add_captive_dns_library()

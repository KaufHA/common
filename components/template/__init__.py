import os
from pathlib import Path

import esphome
import esphome.codegen as cg
from esphome.components.api import wizard
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DOMAIN = "template"

# KAUF: only number/ and select/ are overridden; fall back to the stock package for the other submodules
# Stock ESPHome template component path
_esphome_root = Path(esphome.__file__).parent
_stock_template_path = str(_esphome_root / "components" / "template")

# Custom template folder (this file's directory)
_custom_path = os.path.dirname(__file__)

# Search custom first, then fall back to stock for submodules
__path__ = [_custom_path, _stock_template_path]

# Same namespace as stock template component
template_ns = cg.esphome_ns.namespace("template_")

CODEOWNERS = ["@esphome/core"]

CONF_WIZARD_ROLE = "wizard_role"


def _wizard_role(value: str) -> str:
    """Validate a wizard role set in the configuration."""
    if (
        len(value) > wizard.WIZARD_ROLE_MAX_LENGTH
        or not wizard.WIZARD_ROLE_PATTERN.fullmatch(value)
        or not value.startswith(f"{DOMAIN}.")
    ):
        raise cv.Invalid(
            f"A wizard role of a template entity is {DOMAIN}.<name>: at most "
            f"{wizard.WIZARD_ROLE_MAX_LENGTH} characters, with a name of lowercase letters, "
            "digits and underscores"
        )
    return value


WIZARD_ROLE_SCHEMA = cv.Schema(
    {cv.Optional(CONF_WIZARD_ROLE): cv.All(cv.string_strict, _wizard_role)}
)


def register_wizard_role(config: ConfigType) -> ConfigType:
    """Give the entity the wizard role it sets, if any."""
    if (role := config.get(CONF_WIZARD_ROLE)) is not None:
        wizard.register_entity_role(config[CONF_ID], role)
    return config

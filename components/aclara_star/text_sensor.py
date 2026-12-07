import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC
from esphome.types import ConfigType

from . import CONF_ACLARA_STAR_ID, AclaraStar

DEPENDENCIES = ["aclara_star"]

CONF_STRONGEST_METER = "strongest_meter"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ACLARA_STAR_ID): cv.use_id(AclaraStar),
        # Strongest message heard since boot, from any meter, as
        # "<id> @ <rssi> dBm". Kept in RAM only.
        cv.Optional(CONF_STRONGEST_METER): text_sensor.text_sensor_schema(
            icon="mdi:radio-tower",
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_ACLARA_STAR_ID])
    if sensor_config := config.get(CONF_STRONGEST_METER):
        sens = await text_sensor.new_text_sensor(sensor_config)
        cg.add(hub.set_strongest_meter_text_sensor(sens))

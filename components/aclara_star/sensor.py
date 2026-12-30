import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.sx127x import CONF_SX127X_ID
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    DEVICE_CLASS_GAS,
    DEVICE_CLASS_SIGNAL_STRENGTH,
    DEVICE_CLASS_TIMESTAMP,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_COUNTER,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_DECIBEL_MILLIWATT,
    UNIT_HERTZ,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_ACLARA_STAR_ID, CONF_METER_ID, DOMAIN, AclaraStar

DEPENDENCIES = ["aclara_star"]

CONF_BATTERY = "battery"
CONF_READING = "reading"
CONF_RSSI = "rssi"
CONF_MESSAGE_COUNT = "message_count"
CONF_LAST_SEEN = "last_seen"
CONF_NEIGHBORHOOD_CONSUMPTION = "neighborhood_consumption"
CONF_TUNING_OFFSET = "tuning_offset"

UNIT_CCF = "CCF"
UNIT_CCF_PER_HOUR = "CCF/h"

# These report the one meter named by the hub's meter_id.
METER_SENSORS = (CONF_READING, CONF_RSSI, CONF_BATTERY, CONF_LAST_SEEN)
# These count every meter in earshot.
ALL_METER_SENSORS = (CONF_MESSAGE_COUNT, CONF_NEIGHBORHOOD_CONSUMPTION)
# These report the radio. Only an sx127x is tuned by this component.
RADIO_SENSORS = (CONF_TUNING_OFFSET,)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ACLARA_STAR_ID): cv.use_id(AclaraStar),
        # The meter's register as sent, with no scaling. On the PG&E residential
        # gas meters this was developed with, that is hundreds of cubic feet, as
        # on the meter's dials.
        cv.Optional(CONF_READING): sensor.sensor_schema(
            unit_of_measurement=UNIT_CCF,
            icon="mdi:meter-gas",
            accuracy_decimals=0,
            device_class=DEVICE_CLASS_GAS,
            state_class=STATE_CLASS_TOTAL_INCREASING,
        ),
        cv.Optional(CONF_RSSI): sensor.sensor_schema(
            unit_of_measurement=UNIT_DECIBEL_MILLIWATT,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_SIGNAL_STRENGTH,
            state_class=STATE_CLASS_MEASUREMENT,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        # Raw value the meter sends that is thought to be its battery voltage
        # (inferred, scale unknown). Values seen: 1-14 (legacy), about 156-175 (fast).
        cv.Optional(CONF_BATTERY): sensor.sensor_schema(
            icon="mdi:battery-heart-variant",
            accuracy_decimals=0,
            state_class=STATE_CLASS_MEASUREMENT,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        # Needs the hub's time_id.
        cv.Optional(CONF_LAST_SEEN): sensor.sensor_schema(
            accuracy_decimals=0,
            device_class=DEVICE_CLASS_TIMESTAMP,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        # Messages with a valid CRC since boot, from any meter. Kept in RAM only.
        cv.Optional(CONF_MESSAGE_COUNT): sensor.sensor_schema(
            icon=ICON_COUNTER,
            accuracy_decimals=0,
            state_class=STATE_CLASS_TOTAL_INCREASING,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        # Gas use of all meters in earshot, the hub's own included: the sum of
        # each meter's average hourly usage over the six newest hours it reported.
        # A meter reports about every 6 hours, so it counts in full for 6 hours
        # after it was heard and then fades out over the next 6. Kept in RAM
        # only, so the figure builds up again over 6 hours after a restart.
        cv.Optional(CONF_NEIGHBORHOOD_CONSUMPTION): sensor.sensor_schema(
            unit_of_measurement=UNIT_CCF_PER_HOUR,
            icon="mdi:home-group",
            accuracy_decimals=2,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        # How far from the configured frequency the radio is tuned now, the
        # "Tuning offset" of the log: the board's frequency error as measured
        # from the meters. sx127x only.
        cv.Optional(CONF_TUNING_OFFSET): sensor.sensor_schema(
            unit_of_measurement=UNIT_HERTZ,
            icon="mdi:tune",
            accuracy_decimals=0,
            state_class=STATE_CLASS_MEASUREMENT,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
    }
)


def _final_validate(config: ConfigType) -> ConfigType:
    hub = fv.full_config.get()[DOMAIN]
    if hub[CONF_ID] != config[CONF_ACLARA_STAR_ID]:
        return config
    if CONF_SX127X_ID not in hub:
        for key in RADIO_SENSORS:
            if key in config:
                raise cv.Invalid(
                    f"'{key}' needs an sx127x radio: an sx126x is not tuned by the {DOMAIN} component",
                    path=[key],
                )
    if CONF_METER_ID not in hub:
        for key in METER_SENSORS:
            if key in config:
                raise cv.Invalid(
                    f"'{key}' needs a {CONF_METER_ID} on the {DOMAIN} component",
                    path=[key],
                )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_ACLARA_STAR_ID])
    for key in METER_SENSORS + ALL_METER_SENSORS + RADIO_SENSORS:
        if sensor_config := config.get(key):
            sens = await sensor.new_sensor(sensor_config)
            cg.add(getattr(hub, f"set_{key}_sensor")(sens))

"""Aclara STAR gas/water meter receiver on top of the sx126x or sx127x component.

Receive only. Give `sx126x_id` or `sx127x_id`. The radio entry must be configured
for the same format as `format` here (the two differ in bit rate, so one radio
hears only one):

  legacy  FSK, 2400 bit/s, 1150 Hz deviation, sync CC CC CC D2, payload_length 39
  fast    FSK, 7231 bit/s, 2000 Hz deviation, sync 55 D2 B4, payload_length 26

Bandwidth: 9.7 kHz (legacy) or 19.5 kHz (fast) on an sx126x. An sx127x counts
bandwidth per side: 10.4 kHz (legacy) or 15.6 kHz (fast).

On an sx127x this component replaces the receiver settings (fixed gain, no AFC)
and tunes out the board's crystal error itself, from legacy messages on the
air: see aclara_star.cpp.

The entities are in sensor.py and text_sensor.py.
"""

from esphome import automation
import esphome.codegen as cg
from esphome.components import time
from esphome.components.sx126x import CONF_SX126X_ID, SX126x
from esphome.components.sx127x import CONF_SX127X_ID, SX127x
import esphome.config_validation as cv
from esphome.const import CONF_FORMAT, CONF_ID, CONF_TIME_ID
from esphome.types import ConfigType

CODEOWNERS = ["@jrouvier"]

DOMAIN = "aclara_star"

CONF_ACLARA_STAR_ID = "aclara_star_id"
CONF_METER_ID = "meter_id"
CONF_ON_MESSAGE = "on_message"
CONF_ON_HISTORY = "on_history"
CONF_LOG_FREQUENCY_ERROR = "log_frequency_error"

FORMAT_LEGACY = "legacy"
FORMAT_FAST = "fast"

LEGACY_METER_ID_MASK = 0xFFFFFF

aclara_star_ns = cg.esphome_ns.namespace("aclara_star")
AclaraStar = aclara_star_ns.class_("AclaraStar", cg.Component)
AclaraFormat = aclara_star_ns.enum("AclaraFormat")
FORMATS = {
    FORMAT_LEGACY: AclaraFormat.FORMAT_LEGACY,
    FORMAT_FAST: AclaraFormat.FORMAT_FAST,
}


def _legacy_meter_id(config: ConfigType) -> ConfigType:
    # A legacy message carries only the low 24 bits of the printed MTU ID, so
    # that is what the configured ID is compared as. Either form can be given.
    if config[CONF_FORMAT] == FORMAT_LEGACY and CONF_METER_ID in config:
        config = config.copy()
        config[CONF_METER_ID] &= LEGACY_METER_ID_MASK
    return config


def _history_needs(config: ConfigType) -> ConfigType:
    if CONF_ON_HISTORY not in config:
        return config
    if CONF_METER_ID not in config:
        raise cv.Invalid(f"'{CONF_ON_HISTORY}' needs a {CONF_METER_ID}")
    # A legacy message carries no clock, so its hours are counted back from
    # the time it arrived.
    if config[CONF_FORMAT] == FORMAT_LEGACY and CONF_TIME_ID not in config:
        raise cv.Invalid(
            f"'{CONF_ON_HISTORY}' needs a {CONF_TIME_ID} with the legacy format"
        )
    return config


def _frequency_error_log_needs(config: ConfigType) -> ConfigType:
    if not config[CONF_LOG_FREQUENCY_ERROR]:
        return config
    if CONF_SX127X_ID not in config or config[CONF_FORMAT] != FORMAT_FAST:
        raise cv.Invalid(
            f"'{CONF_LOG_FREQUENCY_ERROR}' needs an sx127x radio and the fast format",
            path=[CONF_LOG_FREQUENCY_ERROR],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(AclaraStar),
            cv.Optional(CONF_SX126X_ID): cv.use_id(SX126x),
            cv.Optional(CONF_SX127X_ID): cv.use_id(SX127x),
            cv.Optional(CONF_FORMAT, default=FORMAT_LEGACY): cv.enum(
                FORMATS, lower=True
            ),
            # The meter that feeds the per-meter sensors: its printed MTU ID.
            # Without it every meter is only logged.
            cv.Optional(CONF_METER_ID): cv.int_range(min=0, max=0xFFFFFFFF),
            cv.Optional(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            # Runs for every message with a valid CRC, from any meter.
            cv.Optional(CONF_ON_MESSAGE): automation.validate_automation(single=True),
            # Runs for every message from the hub's own meter, with the meter's
            # hourly history worked out to clock hours: `meter` (uint32_t, the
            # meter's ID as it is sent), `start` (uint32_t, the UTC epoch second
            # the first hour starts at) and `totals` (std::string, the register
            # at the end of that hour and of each hour after it,
            # comma-separated).
            cv.Optional(CONF_ON_HISTORY): automation.validate_automation(single=True),
            # Experimental, sx127x and fast only: logs the chip's frequency
            # error readings from every fast burst, split into those taken
            # before the sync word and those after it, to find out whether the
            # readings taken before the sync word are good enough to tune from.
            # It changes nothing about the tuning.
            cv.Optional(CONF_LOG_FREQUENCY_ERROR, default=False): cv.boolean,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.has_exactly_one_key(CONF_SX126X_ID, CONF_SX127X_ID),
    _legacy_meter_id,
    _history_needs,
    _frequency_error_log_needs,
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    if sx127x_id := config.get(CONF_SX127X_ID):
        # Changes the class layout, so it has to be a define.
        cg.add_define("USE_ACLARA_STAR_SX127X")
        await cg.register_parented(var, sx127x_id)
    else:
        await cg.register_parented(var, config[CONF_SX126X_ID])
    if config[CONF_LOG_FREQUENCY_ERROR]:
        # Changes the class layout, so it has to be a define.
        cg.add_define("ACLARA_STAR_FEI_LOG")
    cg.add(var.set_format(config[CONF_FORMAT]))
    if (meter_id := config.get(CONF_METER_ID)) is not None:
        cg.add(var.set_meter_id(meter_id))
    if time_id := config.get(CONF_TIME_ID):
        cg.add(var.set_time(await cg.get_variable(time_id)))
    if on_message := config.get(CONF_ON_MESSAGE):
        await automation.build_automation(var.get_message_trigger(), [], on_message)
    if on_history := config.get(CONF_ON_HISTORY):
        cg.add(var.set_has_history(True))
        await automation.build_automation(
            var.get_history_trigger(),
            [(cg.uint32, "meter"), (cg.uint32, "start"), (cg.std_string, "totals")],
            on_history,
        )

"""Writes the hourly history of an Aclara STAR meter into long-term statistics.

The aclara_star ESPHome component fires an `esphome.aclara_history` event each
time it hears its own meter (see BACKFILL.md in this repository):

    meter   the meter ID, used in the statistic's name
    start   UTC epoch second at which the first hour starts
    totals  the register at the end of that hour and of each hour after it,
            comma-separated

Each event becomes hourly rows of the external statistic
`aclara_star:gas_<meter>`, in CCF. A row for an hour that is already there is
replaced, so overlapping messages and several receivers are harmless.

`state` is the register. `sum` is the register minus what it was in the first
hour ever imported, so the series starts at zero and the first hour does not
show the meter's whole lifetime as one hour's use.

A register cannot go down. Hours that an event puts below the last hour
recorded before it are raised to that hour's register, so a sender that places
its history wrongly cannot write negative use. An event that lies wholly below
that hour is written as it is, with a warning: one of the two is wrong, and
raising it would hold the series at what may be the wrong value.

Enable with a line `aclara_star:` in configuration.yaml.
"""

from __future__ import annotations

import asyncio
from datetime import UTC, datetime, timedelta
from itertools import pairwise
import logging

from homeassistant.components.recorder import get_instance
from homeassistant.components.recorder.models import StatisticMeanType
from homeassistant.components.recorder.statistics import (
    async_add_external_statistics,
    get_last_statistics,
    statistics_during_period,
)
from homeassistant.const import UnitOfVolume
from homeassistant.core import Event, HomeAssistant
import homeassistant.helpers.config_validation as cv
from homeassistant.helpers.typing import ConfigType
from homeassistant.util.unit_conversion import VolumeConverter

_LOGGER = logging.getLogger(__name__)

DOMAIN = "aclara_star"
EVENT = "esphome.aclara_history"
MAX_HOURS = 24  # a message holds about eleven
LOOKBACK = timedelta(days=60)  # how far back to look for the hour before an event

CONFIG_SCHEMA = cv.empty_config_schema(DOMAIN)


def _parse(data: dict) -> tuple[str, int, list[float]]:
    """Return meter, start and totals from an event, or raise ValueError."""
    meter = str(data["meter"])
    if not meter.isdigit():
        raise ValueError(f"meter {meter!r} is not a number")
    start = int(data["start"])
    if start <= 0 or start % 3600:
        raise ValueError(f"start {start} is not on the hour")
    totals = [float(v) for v in str(data["totals"]).split(",")]
    if not 0 < len(totals) <= MAX_HOURS:
        raise ValueError(f"{len(totals)} hours")
    if any(b < a for a, b in pairwise(totals)) or totals[0] < 0:
        raise ValueError("totals go down")
    return meter, start, totals


async def async_setup(hass: HomeAssistant, config: ConfigType) -> bool:
    """Listen for history events."""
    bases: dict[str, float] = {}  # per statistic: the register where its sum is zero
    lock = asyncio.Lock()

    async def _base(statistic_id: str, first_total: float) -> float:
        if statistic_id not in bases:
            last = await get_instance(hass).async_add_executor_job(
                get_last_statistics, hass, 1, statistic_id, False, {"state", "sum"}
            )
            rows = last.get(statistic_id)
            if rows and rows[0].get("state") is not None:
                bases[statistic_id] = rows[0]["state"] - (rows[0].get("sum") or 0)
            else:
                bases[statistic_id] = first_total
        return bases[statistic_id]

    def _register_before(statistic_id: str, first: datetime) -> float | None:
        """Return the register of the last hour recorded before `first`."""
        rows = statistics_during_period(
            hass, first - LOOKBACK, first, {statistic_id}, "hour", None, {"state"}
        ).get(statistic_id)
        return rows[-1].get("state") if rows else None

    async def _handle(event: Event) -> None:
        # One event at a time, so that each sees the rows of the one before it.
        async with lock:
            await _import(event)

    async def _import(event: Event) -> None:
        try:
            meter, start, totals = _parse(event.data)
        except (KeyError, TypeError, ValueError) as err:
            _LOGGER.warning("Ignoring %s event: %s", EVENT, err)
            return
        statistic_id = f"{DOMAIN}:gas_{meter}"
        base = await _base(statistic_id, totals[0])
        if totals[0] < base:
            _LOGGER.warning(
                "Ignoring history for %s: it starts at %.2f, below the first "
                "register ever imported (%.2f)",
                statistic_id,
                totals[0],
                base,
            )
            return
        first = datetime.fromtimestamp(start, UTC)
        recorder = get_instance(hass)
        await recorder.async_block_till_done()  # rows of earlier events are queued
        floor = await recorder.async_add_executor_job(
            _register_before, statistic_id, first
        )
        if floor is not None and totals[-1] < floor:
            # Raising these would hold the series at a value that may be the
            # wrong one, for this event and every one after it.
            _LOGGER.warning(
                "%s: history from %s ends at %.2f, below the %.2f of the hour "
                "before it; written as it is",
                statistic_id,
                first.isoformat(),
                totals[-1],
                floor,
            )
        elif floor is not None and totals[0] < floor:
            _LOGGER.info(
                "%s: history from %s starts at %.2f, below the %.2f of the hour "
                "before it; raised to that",
                statistic_id,
                first.isoformat(),
                totals[0],
                floor,
            )
            totals = [max(total, floor) for total in totals]
        stats = [
            {
                "start": first + timedelta(hours=n),
                "state": total,
                "sum": round(total - base, 2),
            }
            for n, total in enumerate(totals)
        ]
        metadata = {
            "statistic_id": statistic_id,
            "source": DOMAIN,
            "name": f"Gas meter {meter}",
            "has_sum": True,
            "mean_type": StatisticMeanType.NONE,
            "unit_class": VolumeConverter.UNIT_CLASS,
            "unit_of_measurement": UnitOfVolume.CENTUM_CUBIC_FEET,
        }
        async_add_external_statistics(hass, metadata, stats)
        _LOGGER.info(
            "Imported %d hours into %s from %s: %.2f to %.2f",
            len(stats),
            statistic_id,
            first.isoformat(),
            totals[0],
            totals[-1],
        )

    hass.bus.async_listen(EVENT, _handle)
    return True

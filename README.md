# aclara_star_esphome

An [ESPHome](https://esphome.io) external component that receives and decodes
Aclara STAR (formerly Hexagram STAR) gas and water meter transmissions via a
Semtech SX126x or SX127x radio (LoRa radio), and publishes the meter reading
to Home Assistant.

It only receives. The component never asks the radio to transmit.

The protocol was worked out from PG&E residential gas meters. Other utilities
use other channels in the 450-470 MHz band, and other meter types may send
fields this decoder does not know. What is specific to PG&E, including its
channel, where to find your meter's ID, and the age of its meters, is in
[PGE-README.md](PGE-README.md).

For other utilities, [utility-frequency-map.csv](utility-frequency-map.csv)
lists channels that may be in use, by area, mostly taken from FCC licences.
Only the PG&E row has been confirmed by receiving meters with this component;
treat the rest as places to start looking.

## What you need

- An ESP32 board with an SX1262/SX1268 or SX1276/SX1278 radio that covers your
  utility's channel. The boards it has been run on are listed
  [below](#recommended-and-tested-hardware). It is not critical that your board be
  designed for 433 MHz: 900 MHz boards, which are more common in the US, work
  fine with slightly reduced sensitivity. What is more important is that you
  use a 433 MHz / 450 MHz antenna.
- ESPHome 2026.10 or newer. Older releases do not compile.
- Your meter's ID (its MTU ID), if you want its reading as a sensor. It is
  often on a sticker attached to the meter. Without it the component still
  logs every meter it hears, and its `strongest_meter` text sensor names the
  loudest one, which you can use to infer your meter's ID.

## Recommended and tested hardware

Boards:

| Board | Radio | Notes | Links |
|---|---|---|---|
| LilyGo T3 LoRa32 V1.6.1, 433 MHz version | SX1278 | Recommended | [LilyGo](https://lilygo.cc/en-us/products/lora3?variant=42272562249909), [Amazon](https://www.amazon.com/dp/B0B45L398K) |
| LilyGo T-Beam Supreme, 915 MHz version | SX1262 | Works, but overkill | [LilyGo](https://lilygo.cc/en-us/products/t-beam-supreme?variant=43067943977141), [Amazon](https://www.amazon.com/dp/B0CXJ71NB6) |

Antennas:

| Antenna | Notes | Link |
|---|---|---|
| Stubby 433 MHz antennas | Work fine. About $7.30 for three. | [Amazon](https://www.amazon.com/dp/B0CL4FB977) |
| HYS 433 MHz antenna | About 9 dB more signal than the stubby antenna. About $10. | [Amazon](https://www.amazon.com/dp/B0BN3B5R22) |

Example configurations for both boards are in [`examples/`](examples).

## Placement

These meters transmit at rather high power, about 3 W, so it is not at all
critical that the receiver be close to your meter. Placing it extremely close
can overload the receiver and clip the signal, which stops it decoding. An
SX127x is the more exposed of the two radios, because this component runs it
at fixed maximum gain.

## Installing

```yaml
external_components:
  - source: github://jrouvier/aclara_star_esphome@main
    components: [aclara_star]
```

## Configuration

The component sits on top of ESPHome's own
[`sx126x`](https://esphome.io/components/sx126x/) or
[`sx127x`](https://esphome.io/components/sx127x/) component, which has to be
set up in FSK mode for the format you want to receive.

Meters send one of two formats. They differ in bit rate, so one radio hears
only one of them. Which one your meter sends is easiest to find by trying
both.

| Radio setting | `legacy` | `fast` |
|---|---|---|
| `modulation` | `FSK` | `FSK` |
| `bitrate` | `2400` | `7231` |
| `deviation` | `1150` | `2000` |
| `bandwidth` on an sx126x | `9_7kHz` | `19_5kHz` |
| `bandwidth` on an sx127x (counted per side) | `10_4kHz` | `15_6kHz` |
| `shaping` | `NONE` | `NONE` |
| `sync_value` | `[0xCC, 0xCC, 0xCC, 0xD2]` | `[0x55, 0xD2, 0xB4]` |
| `payload_length` | `39` | `26` |
| `crc_enable` | `false` | `false` |
| `rx_start` | `true` | `true` |

```yaml
sx127x:
  id: radio
  cs_pin: GPIO18
  rst_pin: GPIO23
  dio0_pin: GPIO26
  modulation: FSK
  frequency: 462412500 # your utility's channel; this one is PG&E's
  bitrate: 2400
  deviation: 1150
  bandwidth: 10_4kHz
  shaping: NONE
  packet_mode: true
  bitsync: true
  sync_value: [0xCC, 0xCC, 0xCC, 0xD2]
  payload_length: 39
  crc_enable: false
  rx_start: true

aclara_star:
  id: aclara
  sx127x_id: radio
  format: legacy
  time_id: ha_time
  meter_id: 12345678

sensor:
  - platform: aclara_star
    reading:
      name: Gas
    rssi:
      name: Gas Meter RSSI
    last_seen:
      name: Gas Meter Last Seen

text_sensor:
  - platform: aclara_star
    strongest_meter:
      name: Strongest Meter
```

Complete configurations are in [`examples/`](examples).

### `aclara_star`

- **sx126x_id** or **sx127x_id** (**Required**, exactly one): the radio.
- **format** (*Optional*): `legacy` or `fast`. Defaults to `legacy`. Must match
  the radio settings above.
- **meter_id** (*Optional*): the MTU ID of the meter that feeds the `reading`,
  `rssi`, `battery` and `last_seen` sensors, as printed on the meter.
  `legacy` messages carry only the low 24 bits of that number (the number
  modulo 16777216). The component makes that reduction itself, so give the
  printed number for either format. The log and `strongest_meter` show
  `legacy` meters by the reduced ID, and that form is accepted here too.
- **time_id** (*Optional*): a [time source](https://esphome.io/components/time/),
  used for `last_seen`.
- **on_message** (*Optional*): an automation run for every message with a
  valid CRC, from any meter.
- **on_history** (*Optional*): an automation run for every message from your
  own meter, with its usage history worked out to clock hours. Needs
  `meter_id`, and `time_id` with the `legacy` format. See
  [Backfilling hourly history](#backfilling-hourly-history).

### `sensor`

All are optional.

- **reading**: the meter's register as sent, with no scaling. On the PG&E
  residential gas meters this was developed with, that is hundreds of cubic
  feet (CCF), as on the meter's dials, and the sensor is set up as a gas total
  in CCF. Give it another
  `unit_of_measurement` and `device_class` if your meter counts something
  else. The last reading is kept in flash and published again after a restart.
- **rssi**: level of the last message from your meter, in dBm.
- **battery**: a raw value the meter sends that follows temperature and is
  thought to be its battery voltage. The scale is not known. Values seen are
  1-14 from `legacy` meters and about 156-175 from `fast` meters.
- **last_seen**: when the last reading arrived, as a timestamp. Needs
  `time_id`.
- **message_count**: valid messages since boot, from any meter.
- **neighborhood_consumption**: gas use of every meter in earshot, yours
  included, in CCF/h. Each message carries the meter's usage for the last
  eleven hours; this is the sum over all meters of the average of the six
  newest. A meter counts in full for 6 hours after it was heard and fades out
  over the next 6. Kept in RAM for up to 256 meters, so it builds up again
  over about 6 hours after a restart.
- **tuning_offset**: how far from the configured frequency the radio is
  tuned, in Hz: the board's frequency error as the component measured it (see
  [SX127x](#sx127x)), the same figure as `Tuning offset` in the log. SX127x
  only. It is published at start and each time the radio is retuned, which
  takes a change of 100 Hz or more (61 Hz in a `fast` build that tunes from
  `fast` messages). On one board a `fast` build shows a lower figure than a
  `legacy` build, 600 Hz lower to start with, because that is where it tunes.

### `text_sensor`

- **strongest_meter** (*Optional*): the strongest message since boot, from any
  meter, as `<id> @ <rssi> dBm`. Useful for finding out which meter is yours.

### In lambdas

`has_reading()`, `get_reading()`, `get_reading_epoch()`, `get_message_count()`,
and for the most recent message from any meter `has_last()`, `get_last_id()`,
`last_has_reading()`, `get_last_reading()`, `get_last_rssi()` and
`get_last_epoch()`.

## Backfilling hourly history

Every message carries the meter's last eleven usage values, so the hours
before a message can be filled in afterwards, including hours when no message
was heard. The component hands them over through `on_history`, and the Home
Assistant integration in `custom_components/aclara_star` of this repository
writes them into long-term statistics for the Energy dashboard.
[BACKFILL.md](BACKFILL.md) has the setup and the details.

## Finding your meter

If you cannot read the ID off the meter, leave `meter_id` out and watch the log. Every decoded message is logged with
its ID, reading and level; the one whose reading matches your meter's dials is
yours. A meter sends about every six hours, so with only a few in range there
can be long gaps.

## Radio notes

### SX126x

With ESPHome before 2026.12, the component adds two settings ESPHome's
`sx126x` does not offer: boosted receive gain, and image calibration for
456-468 MHz. The calibration band is fixed, so on a channel outside it the
image rejection will be poorer.

From ESPHome 2026.12, `sx126x` no longer lets another component write to the
chip, so both settings are left out. The radio then runs with its normal
receive gain, which is less sensitive than boosted gain, and with ESPHome's
own image calibration, which for 462.4125 MHz is the one for 470-510 MHz. The
line `Boosted Rx gain` in the log at startup shows which you have.

### SX127x

The component replaces the receiver settings ESPHome's `sx127x` makes: it
sets fixed maximum gain and turns off the chip's AFC and preamble trigger, so
`preamble_detect` and `rx_floor` have no effect. The chip's own AGC and AFC
run once per trigger, and a `legacy` preamble is too short to trigger on
without also triggering on noise.

Without AFC the chip decodes only when tuned within a few hundred Hz of the
meter, which is closer than a board with a plain crystal manages. So the
component measures the board's frequency error from `legacy` messages on the
air, adds it to `frequency`, and keeps it in flash. Consequences:

- A new board decodes nothing until it has heard a few `legacy` messages. The
  log shows each step as `Tuning offset` at `DEBUG` level, and the
  `tuning_offset` sensor shows the figure in use.
- A `fast` build starts the same way, from `legacy` messages, tuned 600 Hz
  below the `legacy` figure. That gap was measured at one site and may not
  hold elsewhere, and on a channel with no `legacy` meters a new SX127x board
  will not get started.
- Once a `fast` build has matched a sync word, it tunes from `fast` messages
  only: each one in which the sync word matched moves the tuning 10 Hz toward
  the frequency error read before the sync word. Nothing else on the channel
  moves it, which matters next to a strong transmitter on a nearby frequency:
  a `legacy` build takes every carrier as long as a `legacy` message for a
  meter. If a `fast` build matches no sync word for a day, it goes back to
  the way it started.

At `VERBOSE` level the component also logs every carrier it sees on the
channel, decoded or not, which tells a deaf radio from a quiet channel.

To see what a `fast` build tunes from, set `log_frequency_error: true` under
`aclara_star:` (SX127x and `fast` only). It logs one `FEI log:` line at
`DEBUG` level for each message in which the sync word matched, with the
frequency error readings taken before the sync word and after it. It changes
nothing about the tuning.

## On-air formats

Both formats are 2-FSK with a CRC-16 (polynomial 0x1021, initial value 0xFFFF)
over the message bits in the order sent.

| | `legacy` | `fast` |
|---|---|---|
| Bit rate | 1200 bit/s differential Manchester (2400 chips/s) | 7231.5 bit/s NRZ |
| Deviation | about 1.15 kHz | about 2 kHz |
| Sync | chips `CC CC CC D2` | `55 D2 B4` |
| Length | 156 bits including CRC | 13 or 23-26 bytes including CRC |
| Meter ID | low 24 bits of the MTU ID | whole MTU ID |

The field layouts are in
[`aclara_decode.h`](components/aclara_star/aclara_decode.h), which has no
ESPHome dependencies. Several fields are inferred from observation and are
marked so in the code and the log (`model?`, `battery?`). The decoder repairs
up to four chip errors in a `legacy` message and one bit error in a `fast`
one; such messages are logged as `repaired`.

## Development

The code follows ESPHome's
[code standards](https://developers.esphome.io/contributing/code/), with its
`.clang-format` and Ruff settings copied here. To run the same checks as CI:

```sh
uvx ruff check components && uvx ruff format --check components
uvx clang-format --dry-run --Werror components/aclara_star/*.h components/aclara_star/*.cpp
for f in tests/*-*.yaml tests/minimal.yaml; do esphome compile "$f"; done
```

## License

GNU General Public License v3.0. See [LICENSE](LICENSE).

## Legal

Receiving these transmissions may be regulated where you live; check before
you use this. This project is not affiliated with Aclara or any utility.

# Backfilling hourly gas history into Home Assistant

A meter is heard a few times a day at best, and Home Assistant records each
reading at the moment it arrives. But every message also carries the meter's
last eleven usage values. This guide sets up Home Assistant to use them, so
the Energy dashboard shows gas use hour by hour, including hours in which no
message was heard.

It has two parts, and both are in this repository:

1. The ESPHome component works the usage values out to clock hours and sends
   them to Home Assistant as an event, each time it hears your meter.
2. A small Home Assistant integration turns each event into long-term
   statistics.

The second part is needed because ESPHome can only give Home Assistant a value
for "now". Past hours have to be written as statistics, and Home Assistant has
no built-in action for that.

## What you get

A statistic named `aclara_star:gas_<meter ID>`, shown as "Gas meter
<meter ID>", in CCF, with one value per hour. The ID is the one the meter
sends, as in the log. It is separate from the `reading`
sensor, which keeps working as before.

## 1. ESPHome: send the history

Your configuration needs a `meter_id`, and with the `legacy` format a
`time_id`, since a legacy message carries no time of its own. Add `on_history`
to the `aclara_star` entry:

```yaml
aclara_star:
  id: aclara
  sx127x_id: radio
  format: legacy
  time_id: ha_time
  meter_id: 12345678
  on_history:
    - homeassistant.event:
        event: esphome.aclara_history
        data:
          meter: !lambda return to_string(meter);
          start: !lambda return to_string(start);
          totals: !lambda return totals;
```

`on_history` runs for every message from your own meter and gives three
variables:

- `meter` (`uint32_t`): the meter's ID as it is sent, which names the
  statistic. For a `legacy` meter that is the low 24 bits of the printed ID,
  the same number the log shows.
- `start` (`uint32_t`): the UTC epoch second at which the first hour starts.
- `totals` (`std::string`): the meter's register at the end of that hour and
  of each hour after it, comma-separated, for example
  `12908.00,12908.25,12909.29`.

Events from ESPHome devices need no extra permission in Home Assistant. The
"Allow the device to perform Home Assistant actions" option is not needed.

## 2. Home Assistant: install the integration

With [HACS](https://hacs.xyz/), click this button. It opens the repository in
the HACS of your own Home Assistant, ready to download:

[![Open your Home Assistant instance and open this repository in HACS.](https://my.home-assistant.io/badges/hacs_repository.svg)](https://my.home-assistant.io/redirect/hacs_repository/?owner=jrouvier&repository=aclara_star_esphome&category=integration)

Or add it in HACS yourself:

1. In HACS, open the menu and choose **Custom repositories**.
2. Add `https://github.com/jrouvier/aclara_star_esphome` with the type
   **Integration**.
3. Find "Aclara STAR history" in HACS and download it.

Or by hand: copy the folder `custom_components/aclara_star` from this
repository into the `custom_components` folder of your Home Assistant
configuration directory.

Then add this line to `configuration.yaml` and restart Home Assistant:

```yaml
aclara_star:
```

There is nothing else to configure. The integration listens for the
`esphome.aclara_history` event from any ESPHome device.

## 3. Use it in the Energy dashboard

The statistic appears after the first message from your meter. Then go to
**Settings > Dashboards > Energy**, and under **Gas consumption** add
"Gas meter <meter ID>". If the `reading` sensor is already listed there,
remove it, or the same gas is counted twice.

## Checking that it works

- The device log shows a line starting `History from epoch` each time your
  meter is heard.
- **Developer tools > Events**: listen for `esphome.aclara_history`.
- **Developer tools > Statistics**: look for `aclara_star:gas_<meter ID>`.
- To see the integration's own log lines, set its level to `info`:

  ```yaml
  logger:
    logs:
      custom_components.aclara_star: info
  ```

You can test the Home Assistant side without waiting for the meter by firing
the event from **Developer tools > Events** with data like this (`start` must
be on the hour, and the totals must not go down):

```yaml
meter: "99999999"
start: "1796558400"
totals: "100.00,100.50,101.00"
```

## How the hours are placed

- A `fast` message carries the hour of its reading. Its usage values are clock
  hours ending at that hour, so they map straight onto Home Assistant's hours.
- A `legacy` message carries no time. These meters send every 5.80 hours and
  move their history six places each time, so each value covers 58 minutes,
  not an hour. The 5.80 hours was determined from 189 PG&E gas meters: 5.74 to
  5.85 hours over 736 intervals between their messages. The component takes
  the newest value to end when the message arrives, and spreads the values
  over clock hours in proportion. This is why the hourly figures have
  fractions although the meter counts in whole units.

## Limits

- **Coverage.** Eleven values reach back 11 hours (`fast`) or about 10.6 hours
  (`legacy`). If the gap between two received messages is longer, the hours in between have no detail. The total stays right: the use from the gap shows up
  in the first hour of the next message's history.
- **Legacy timing is partly assumed.** That the newest value ends at the moment
  of sending has not been proven. If it is wrong, all hours are shifted by the
  same constant amount.
- **The series starts at zero.** The statistic's `sum` counts from the first
  hour ever imported, so the first hour does not show the meter's lifetime use.
  Its `state` is the meter's register.
- **History older than the first import is refused.** Events whose totals are
  below the first register ever imported are ignored, with a warning in the
  log.
- **Use never goes negative.** A register cannot go down, so the integration
  raises hours that an event puts below the last hour recorded before it. The
  log has a line for each time, at level `info`. Only an event that lies
  wholly below that hour is written as it is, with a warning, because then
  the earlier hour may be the wrong one.
- **A meter that stops keeping its history gets wrong hours.** One `legacy`
  meter with a weak module was found to add only seven values to its history
  in the 23.3 hours between two messages: five right after a message, then one
  value holding everything used in the next 17.5 hours, then one more. Nothing
  in the message says so, and the component places all eleven values as
  58 minutes each. For such a meter the daily total is right and the hours are
  not.
- **Several receivers are fine.** Importing an hour again replaces it, so
  overlapping messages, or two boards hearing the same meter, do no harm.
- **Units.** The values are written as CCF, which is what the PG&E residential
  gas meters this was developed with count in. A meter that counts in another
  unit would be mislabeled.
- **Only port 1** of a `fast` meter with two registers is used.

## Removing it

Remove the `aclara_star:` line and the `custom_components/aclara_star` folder,
and restart. The statistic stays until you delete it under **Developer tools >
Statistics**.

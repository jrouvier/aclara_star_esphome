# PG&E notes

What is specific to Pacific Gas and Electric (PG&E) gas meters when using the
[`aclara_star`](README.md) component. The component was developed with these
meters.

## Settings

- **Channel:** 462.4125 MHz, so `frequency: 462412500` on the radio. This was
  found at one location; other parts of PG&E's territory may use other
  channels. See [utility-frequency-map.csv](utility-frequency-map.csv).
- **Reading:** residential gas meters count hundreds of cubic feet (CCF), as
  on the meter's dials, which is how the `reading` sensor is set up.
- **Format:** both `legacy` and `fast` meters have been heard on the channel.

## Finding your meter's ID

The ID the component needs is the MTU ID of the radio module, which is often
on a sticker attached to the meter. The meter number on a PG&E bill is a
different number and likely has no relation to the ID the meter transmits.

If you cannot read it off the meter, see
[Finding your meter](README.md#finding-your-meter).

## First-generation gas modules

The radio on a PG&E gas meter is a battery-powered module attached to the
outside of the meter. PG&E's filings with the California Public Utilities
Commission say this about the original ones:

- They were installed from 2006 to 2013, as a one-way system PG&E calls Gas
  AMI 1.0 or Gas SmartMeter. Aclara is named as the vendor.
- The system was approved in 2006 with an expected 20-year useful life. PG&E
  later moved to a 15-year average life, and reported that many modules would
  not last 20 years, mainly because of shorter-than-expected battery life and
  failing plastic casings.
- In 2024 PG&E told the Commission the modules "are now approaching or have
  reached the end of their useful lives". It had replaced about 1.86 million
  first-generation modules from 2014 through 2022, and forecast about
  2.9 million more replacements from 2023 through 2030.
- The replacement system, Gas AMI 2.0, is to come from Aclara and Itron.

The filings do not describe radio formats. That the `legacy` format here is
what those first-generation modules send is this project's assumption, not
something the filings say. If it is right, a `legacy` meter may be changed for
a newer module at any time; it would then have a new ID, and may send a format
this component does not decode.

Sources, all in CPUC proceeding A.24-03-011:

- [Application of PG&E for Comprehensive Gas Advanced Metering Infrastructure
  Replacement Program](https://docs.cpuc.ca.gov/PublishedDocs/Efile/G000/M527/K230/527230482.PDF),
  March 14, 2024: installation dates, useful life, failure modes, vendors.
- [PG&E's prepared testimony for that application](https://docs.cpuc.ca.gov/PublishedDocs/SupDoc/A2403011/7148/527440696.pdf),
  March 14, 2024: replacement counts and forecast.
- [Proposed decision approving the settlement agreement](https://docs.cpuc.ca.gov/PublishedDocs/Published/G000/M584/K833/584833313.PDF),
  2025: the Commission's summary of the same facts.

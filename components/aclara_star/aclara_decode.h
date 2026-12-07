#pragma once

// Aclara STAR message decoders (LEGACY and FAST formats). No ESPHome dependencies, so it can be
// compiled and tested on a host. The message layouts are described in the README.

#include <cstdint>
#include <cstring>

namespace esphome::aclara_star {

static constexpr int LEGACY_BITS = 156;
static constexpr int LEGACY_BYTES = 39;  // 312 chips
static constexpr int LEGACY_USAGE_HOURS = 11;
static constexpr int LEGACY_MAX_REPAIR = 4;

struct LegacyMessage {
  bool crc_ok{false};
  uint8_t chip_errors{0};      // bit boundaries with no transition
  uint8_t corrected_chips{0};  // chips flipped to make the CRC pass
  uint8_t head{0};             // bits 0-3: 0011 in every message seen; bits 4-7 unknown, steady per meter
  uint32_t id{0};              // low 24 bits of the printed MTU ID
  uint8_t model{0};            // bits 32-35: fixed per meter, probably a model code (inferred)
  uint8_t battery{0};          // bits 36-39: 1-14 seen, follows temperature, probably battery voltage (inferred)
  uint32_t reading{0};
  uint8_t usage[LEGACY_USAGE_HOURS]{};  // newest first
  uint8_t tail{0};                      // bits 137-139: 000 in every message seen
};

// CRC-16, poly 0x1021, init 0xFFFF, over bits in the order received. Message plus CRC gives 0.
inline uint16_t crc16_bits(const uint8_t *bits, int n) {
  uint16_t crc = 0xFFFF;
  for (int i = 0; i < n; i++) {
    uint16_t top = ((crc >> 15) & 1) ^ bits[i];
    crc = (uint16_t) (crc << 1);
    if (top)
      crc ^= 0x1021;
  }
  return crc;
}

// The radio delivers bytes MSB first: one array element per received bit, in the order received.
inline void unpack_bits(const uint8_t *rx, uint8_t *out, int nbits) {
  for (int i = 0; i < nbits; i++)
    out[i] = (rx[i / 8] >> (7 - i % 8)) & 1;
}

// Fields are sent LSB first: the first bit received is bit 0 of the value.
inline uint32_t lsb_field(const uint8_t *bits, int start, int len) {
  uint32_t v = 0;
  for (int i = 0; i < len; i++)
    v |= (uint32_t) bits[start + i] << i;
  return v;
}

inline void chips_to_bits(const uint8_t *chips, uint8_t *bits) {
  for (int i = 0; i < LEGACY_BITS; i++)
    bits[i] = chips[2 * i] != chips[2 * i + 1];
}

// rx: the 39 bytes the radio delivers after the sync word CC CC CC D2.
// Returns true when the CRC passes (possibly after repair); fields are filled either way.
inline bool decode_legacy(const uint8_t *rx, LegacyMessage &m) {
  uint8_t chips[2 * LEGACY_BITS], bits[LEGACY_BITS];
  int bad[LEGACY_MAX_REPAIR];
  int nbad = 0;

  m = LegacyMessage();
  unpack_bits(rx, chips, 2 * LEGACY_BITS);

  // Differential Manchester: the level always changes at a bit boundary.
  for (int i = 0; i < LEGACY_BITS; i++) {
    int left = i ? chips[2 * i - 1] : 0;  // the sync word ends in a 0 chip
    if (left == chips[2 * i]) {
      if (nbad < LEGACY_MAX_REPAIR)
        bad[nbad] = i;
      nbad++;
    }
  }
  m.chip_errors = nbad;  // at most LEGACY_BITS

  chips_to_bits(chips, bits);
  m.crc_ok = crc16_bits(bits, LEGACY_BITS) == 0;

  // Each boundary without a transition has one wrong chip beside it: try both sides.
  if (!m.crc_ok && nbad >= 1 && nbad <= LEGACY_MAX_REPAIR) {
    for (int combo = 0; combo < (1 << nbad) && !m.crc_ok; combo++) {
      uint8_t c[2 * LEGACY_BITS], b[LEGACY_BITS];
      memcpy(c, chips, sizeof c);
      for (int k = 0; k < nbad; k++) {
        // flip the chip after the boundary, or the one before it (the first boundary has none before)
        const bool before = ((combo >> k) & 1) && bad[k] > 0;
        c[2 * bad[k] - (before ? 1 : 0)] ^= 1;
      }
      chips_to_bits(c, b);
      if (crc16_bits(b, LEGACY_BITS) == 0) {
        memcpy(bits, b, sizeof bits);
        m.crc_ok = true;
        m.corrected_chips = nbad;
      }
    }
  }

  m.head = lsb_field(bits, 0, 8);
  m.id = lsb_field(bits, 8, 24);
  m.model = lsb_field(bits, 32, 4);
  m.battery = lsb_field(bits, 36, 4);
  m.reading = lsb_field(bits, 40, 20);
  for (int h = 0; h < LEGACY_USAGE_HOURS; h++)
    m.usage[h] = lsb_field(bits, 60 + 7 * h, 7);
  m.tail = lsb_field(bits, 137, 3);
  return m.crc_ok;
}

// ---------------------------------------------------------------------------
// FAST format: 7231.5 bit/s NRZ, sync 55 D2 B4, 26 bytes from the radio.

static constexpr int FAST_BYTES = 26;
static constexpr int FAST_USAGE_HOURS = 11;
static constexpr uint8_t FAST_TYPE_READING = 0x41;
static constexpr uint8_t FAST_TYPE_SHORT = 0x21;
// A reading message is 20 fixed bytes, then a 1-4 byte reading; its last bytes hold the usage nibbles.
static constexpr int FAST_READING_FIXED_BYTES = 20;
static constexpr int FAST_USAGE_BYTES = (FAST_USAGE_HOURS + 1) / 2;

struct FastMessage {
  uint8_t corrected_bits{0};
  uint8_t length{0};            // message bytes without the CRC; FAST_BYTES when the header is not recognised
  uint8_t bytes[FAST_BYTES]{};  // message bytes (each received byte bit-reversed)
  uint8_t type{0};              // bytes[1]
  bool has_id{false};
  uint32_t id{0};  // the printed MTU ID
  bool has_reading{false};
  uint32_t reading{0};
  uint8_t port{0};
  bool flag{false};       // bytes[13] bit 7: fixed per meter, perhaps a coarser counting unit (unproven)
  uint8_t battery{0};     // bytes[12]: follows outdoor temperature, probably battery voltage (inferred)
  bool has_clock{false};  // meter clock, UTC
  uint16_t year{0};
  uint8_t month{0}, day{0}, hour{0};
  uint8_t usage[FAST_USAGE_HOURS]{};  // newest first
};

// The known messages: type byte, length-code byte, and length including the two CRC bytes.
// The repair search tries the lengths in this order.
struct FastLength {
  uint8_t type, code, length;
};
static constexpr FastLength FAST_LENGTHS[] = {
    {FAST_TYPE_SHORT, 0x40, 13},   {FAST_TYPE_READING, 0x10, 23}, {FAST_TYPE_READING, 0x18, 24},
    {FAST_TYPE_READING, 0x20, 25}, {FAST_TYPE_READING, 0x28, 26},
};

// Length including the two CRC bytes, from the type and length-code bytes; 0 if unknown.
inline int fast_length(uint8_t b1, uint8_t b2) {
  for (const auto &l : FAST_LENGTHS) {
    if (l.type == b1 && l.code == b2)
      return l.length;
  }
  return 0;
}

// Message bytes are sent LSB first.
inline void fast_bits_to_bytes(const uint8_t *bits, uint8_t *by) {
  for (int i = 0; i < FAST_BYTES; i++)
    by[i] = lsb_field(bits, 8 * i, 8);
}

// rx: the 26 bytes the radio delivers after the sync word 55 D2 B4.
// Returns true when the CRC passes (possibly after repairing one bit).
inline bool decode_fast(const uint8_t *rx, FastMessage &m) {
  uint8_t bits[8 * FAST_BYTES];
  m = FastMessage();
  unpack_bits(rx, bits, 8 * FAST_BYTES);
  fast_bits_to_bytes(bits, m.bytes);

  int n = fast_length(m.bytes[1], m.bytes[2]);
  bool ok = n && crc16_bits(bits, 8 * n) == 0;
  if (!ok) {
    // The radio gives hard bits only: try each single bit at each possible length,
    // and keep the result only if the header then agrees with that length.
    for (const auto &l : FAST_LENGTHS) {
      const int nt = l.length;
      for (int i = 0; i < 8 * nt && !ok; i++) {
        uint8_t rb[FAST_BYTES];
        bits[i] ^= 1;
        if (crc16_bits(bits, 8 * nt) == 0) {
          fast_bits_to_bytes(bits, rb);
          if (fast_length(rb[1], rb[2]) == nt) {
            memcpy(m.bytes, rb, sizeof rb);
            n = nt;
            ok = true;
            m.corrected_bits = 1;
          }
        }
        bits[i] ^= 1;
      }
    }
  }
  const uint8_t *by = m.bytes;
  const int nby = (n ? n : FAST_BYTES) - 2;
  m.length = nby;
  m.type = by[1];

  if (m.type == FAST_TYPE_READING) {
    m.has_id = true;
    m.id = by[3] | (by[4] << 8) | (by[5] << 16) | ((uint32_t) by[6] << 24);
    m.battery = by[12];

    const uint32_t v = ((uint32_t) by[7] << 24) | (by[8] << 16) | (by[9] << 8) | by[10];
    m.year = 2000 + (v >> 26);
    m.month = (v >> 22) & 15;
    m.day = (v >> 17) & 31;
    m.hour = (v >> 12) & 31;
    m.has_clock = (v & 0xFFF) == 0 && m.month >= 1 && m.month <= 12 && m.day >= 1 && m.day <= 31 && m.hour <= 23;

    // Bit 7 of byte 13 is a fixed per-meter flag (set on about 2% of the meters observed); the layout is the same.
    const int width = nby - FAST_READING_FIXED_BYTES;  // bytes in the reading
    if (width >= 1 && (by[13] & 0x33) == 0 && ((by[13] >> 2) & 3) + 1 == width) {
      m.has_reading = true;
      m.flag = (by[13] & 0x80) != 0;
      for (int i = 0; i < width; i++)
        m.reading |= (uint32_t) by[14 + i] << (8 * i);
      m.port = 1 + ((by[13] >> 6) & 1);
      for (int i = 0; i < FAST_USAGE_HOURS; i++) {
        const uint8_t u = by[nby - FAST_USAGE_BYTES + i / 2];
        m.usage[i] = (i & 1) ? u >> 4 : u & 15;
      }
    }
  }
  return ok;
}

}  // namespace esphome::aclara_star

#include "aclara_star.h"
#include "aclara_decode.h"
#include <algorithm>
#include <cmath>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/version.h"

namespace esphome::aclara_star {

ESPHOME_LOG_TAG(TAG, "aclara_star");

#ifdef USE_ACLARA_STAR_SX127X
// FSK-mode registers. sx127x_reg.h has some of these under other names or not at all.
static constexpr uint8_t SX_REG_FRF_MSB = 0x06;
static constexpr uint8_t SX_REG_LNA = 0x0C;
static constexpr uint8_t SX_REG_RX_CONFIG = 0x0D;
static constexpr uint8_t SX_REG_RSSI_CONFIG = 0x0E;
static constexpr uint8_t SX_REG_RSSI_VALUE = 0x11;
static constexpr uint8_t SX_REG_AFC_FEI = 0x1A;
static constexpr uint8_t SX_REG_FEI_MSB = 0x1D;
static constexpr uint8_t SX_REG_FEI_LSB = 0x1E;
static constexpr uint8_t SX_REG_IRQ_FLAGS1 = 0x3E;
static constexpr uint8_t SX_LNA_GAIN_MAX = 0x20;       // G1
static constexpr uint8_t SX_RX_CONFIG_MANUAL = 0x00;   // no AGC, no AFC, no trigger
static constexpr uint8_t SX_RX_CONFIG_MASK = 0x1F;     // the bits above; the rest are restart commands
static constexpr uint8_t SX_RSSI_SMOOTHING_64 = 0x05;  // a few ms
static constexpr uint8_t SX_AFC_CLEAR = 0x02;
static constexpr uint8_t SX_IRQ1_SYNC_ADDRESS_MATCH = 0x01;
static constexpr float SX_FSTEP_HZ = 32000000.0f / 524288.0f;

static constexpr float CARRIER_DB = 10.0f;        // this far above the floor counts as a carrier
static constexpr uint32_t CARRIER_GAP_MS = 40;    // this long below it ends the carrier
static constexpr uint32_t CARRIER_MAX_MS = 3000;  // longer than this is a new noise floor, not a meter
// A carrier this long is a LEGACY message, whose chips are half ones and half
// zeros, so the chip's frequency error readings average out to the true offset.
static constexpr uint32_t TUNE_MIN_MS = 100;
static constexpr uint32_t TUNE_MAX_MS = 220;
static constexpr int TUNE_MIN_READINGS = 5;
static constexpr int32_t TUNE_LIMIT_HZ = 8000;  // more than this is not crystal error
static constexpr int32_t TUNE_STEP_HZ = 100;    // retune only for a change this large
static constexpr int32_t TUNE_SAVE_HZ = 100;    // write to flash only for a change this large
static constexpr uint32_t TUNE_PREF = 0x7E0FF5E7;
// At the one site where this was measured, FAST meters transmit below LEGACY
// ones: an SDR put 35 FAST carriers at about -500 Hz and LEGACY ones at about
// +150 Hz on its own scale, and one SX1278's AFC, tried on FAST messages,
// settled 500 Hz below the LEGACY figure. The offset is measured from LEGACY
// carriers, so FAST is tuned this much lower. Other sites may differ. A FAST build
// only starts from this figure: once it has matched a sync word it tunes itself
// from FAST bursts (see track_fast_tuning_), and what it keeps is its own tuning
// plus this.
static constexpr float FAST_BELOW_LEGACY_HZ = 600.0f;
// A FAST burst is about 49 ms: about 5 ms of carrier at the centre frequency, 96
// alternating bits (13.3 ms), the sync word 16 bits after them, then the data.
// Up to the end of the sync word the bits are half ones and half zeros, so a
// frequency error reading taken before the chip has matched the sync word is
// unbiased. The data is mostly zeros, and readings taken in it are low. loop()
// passes about every 16 ms, so about one reading per burst falls before the
// sync word. A single reading can be far out (the edge of the carrier, a few
// bits of the sync word), so each burst moves the tuning by a fixed small step
// in the direction of its readings, whatever their size.
static constexpr float FAST_TUNE_STEP_HZ = 10.0f;
static constexpr int FAST_TUNE_DEAD_HZ = 50;  // a reading within this is on target; the chip reads in steps of 61 Hz
// A reading further out than this is not of the burst that matched: the chip cannot match a sync word that far
// off. It is the edge of the carrier, or a stronger transmitter on the next channel at the same moment.
static constexpr int FAST_TUNE_FAR_HZ = 3000;
static constexpr int32_t FAST_RETUNE_HZ = 61;  // retune for a change of one step of the chip
// Without a sync word for this long, carriers that only look like LEGACY messages are used again
static constexpr uint32_t FAST_TUNE_LOST_MS = 24UL * 60 * 60 * 1000;
#ifdef ACLARA_STAR_FEI_LOG
// The frequency error log (log_frequency_error) shows what track_fast_tuning_ works from, and the readings taken
// in the data beside it.
static constexpr float FEI_LOG_DEVIATION_HZ = 2000.0f;  // of a FAST meter, to work out what unbalanced data adds
static constexpr uint32_t FEI_LOG_PACKET_MS = 300;      // a packet this recent belongs to the carrier that just ended
#endif

static uint8_t read_reg(Radio *radio, uint8_t reg) {
  radio->enable();
  radio->write_byte(reg & 0x7F);
  uint8_t value = radio->read_byte();
  radio->disable();
  return value;
}

static void write_reg(Radio *radio, uint8_t reg, uint8_t value) {
  radio->enable();
  radio->write_byte(reg | 0x80);
  radio->write_byte(value);
  radio->disable();
}
#elif ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 12, 0)
// From ESPHome 2026.12 the sx126x component gives other components no SPI access to the chip, and it has no
// setting for boosted receive gain or for the image calibration band. So tune_radio_() can set neither.
#define ACLARA_STAR_SX126X_AS_CONFIGURED
#else
// Not in sx126x_reg.h. The image calibration bounds are in 4 MHz steps: 0x72-0x75 is 456-468 MHz.
static constexpr uint8_t SX_IMAGE_CAL_FREQ1 = 0x72;
static constexpr uint8_t SX_IMAGE_CAL_FREQ2 = 0x75;
static constexpr uint16_t SX_REG_RX_GAIN = 0x08AC;
static constexpr uint8_t SX_RX_GAIN_BOOSTED = 0x96;
#endif

#ifdef USE_TIME
static constexpr uint32_t TIME_POLL_MS = 5000;
static const char *const TIME_INTERVAL = "time";
#endif

// How long one usage value covers. A fast meter reads on the hour, every six hours. A legacy meter sends every
// 5.80 hours and its history moves six places each time, so its "hours" are 58 minutes. The 5.80 hours was
// determined from 189 PG&E gas meters: 5.74 to 5.85 hours over 736 intervals between their messages.
static constexpr uint32_t FAST_PERIOD_S = 3600;
static constexpr uint32_t LEGACY_PERIOD_S = 3480;
// Clock hour boundaries in one history: eleven periods of at most an hour touch at most twelve.
static constexpr size_t HISTORY_MAX_HOURS = 12;
static_assert(LEGACY_USAGE_HOURS < HISTORY_MAX_HOURS && FAST_USAGE_HOURS < HISTORY_MAX_HOURS, "history too long");
static_assert(LEGACY_PERIOD_S <= 3600 && FAST_PERIOD_S <= 3600, "a period is at most an hour");

// Neighborhood consumption. A meter reports about every six hours, and the six newest
// hourly values of a message are the ones its previous message did not have.
static constexpr int NEIGHBOR_HOURS = 6;
static constexpr uint32_t NEIGHBOR_HOLD_MS = NEIGHBOR_HOURS * 3600000UL;  // counts in full this long
static constexpr uint32_t NEIGHBOR_FADE_MS = NEIGHBOR_HOURS * 3600000UL;  // then fades to nothing over this long
static constexpr uint32_t NEIGHBOR_UPDATE_MS = 60000;
static_assert(NEIGHBOR_HOURS <= LEGACY_USAGE_HOURS && NEIGHBOR_HOURS <= FAST_USAGE_HOURS, "not that many hours");

// Hourly usage values as a comma-separated list.
static void format_usage(char *buf, size_t size, const uint8_t *usage, int hours) {
  size_t pos = 0;
  for (int h = 0; h < hours; h++)
    pos = buf_append_printf(buf, size, pos, "%s%u", h ? "," : "", usage[h]);
}

void AclaraStar::setup() {
  if (this->has_meter_id_) {
    this->pref_ = global_preferences->make_preference<Saved>(fnv1_hash("aclara_star") ^ this->meter_id_);
    Saved saved;
    if (this->pref_.load(&saved) && saved.meter_id == this->meter_id_) {
      this->has_reading_ = true;
      this->reading_ = saved.reading;
      this->reading_epoch_ = saved.epoch;
#ifdef USE_SENSOR
      if (this->reading_sensor_ != nullptr)
        this->reading_sensor_->publish_state(saved.reading);
      if (this->last_seen_sensor_ != nullptr && saved.epoch != 0)
        this->last_seen_sensor_->publish_state(saved.epoch);
#endif
    }
  }
#ifdef USE_SENSOR
  if (this->message_count_sensor_ != nullptr)
    this->message_count_sensor_->publish_state(0);
  if (this->neighborhood_sensor_ != nullptr) {
    this->neighbors_ = std::make_unique<Neighbor[]>(NEIGHBORS);  // only when the sensor is configured
    this->publish_neighborhood_();
    this->set_interval(NEIGHBOR_UPDATE_MS, [this]() { this->publish_neighborhood_(); });
  }
#endif

  if (this->parent_->is_failed()) {
    this->mark_failed(LOG_STR("Radio failed"));
    return;
  }
  this->tune_radio_();
  this->parent_->register_listener(this);
}

#ifdef USE_ACLARA_STAR_SX127X
// The sx127x component sets the chip to measure gain and frequency offset once,
// on a preamble, and to hold both until a packet arrives. That does not work
// for these meters: a LEGACY preamble is 24 chips, and a detector short enough to catch it
// fires on noise many times a second, each time leaving the chip set up for
// noise. So the chip is given settings that need no trigger: maximum LNA gain
// and no AFC.
//
// Without AFC the chip decodes only when it is tuned within a few hundred Hz of
// the meter, because the tones are only 1.15 kHz (LEGACY) or 2 kHz (FAST) from
// the carrier. A board with a plain crystal is further off than that, so the
// offset is measured from the meters themselves (see track_tuning_) and kept
// in flash.
void AclaraStar::tune_radio_() {
  auto *radio = this->parent_;
  this->tune_pref_ = global_preferences->make_preference<int32_t>(TUNE_PREF);
  int32_t saved;
  if (this->tune_pref_.load(&saved) && std::abs(saved) <= TUNE_LIMIT_HZ) {
    this->tune_hz_ = saved;
    this->tune_saved_hz_ = saved;
    this->tune_count_ = 255;  // already settled
    // A board that has been tuned is close enough to match FAST sync words
    this->tune_by_sync_ = this->format_ == FORMAT_FAST;
  }
  this->tune_sync_ms_ = millis();
  this->base_frf_ = (read_reg(radio, SX_REG_FRF_MSB) << 16) | (read_reg(radio, SX_REG_FRF_MSB + 1) << 8) |
                    read_reg(radio, SX_REG_FRF_MSB + 2);

  radio->set_mode_standby();
  write_reg(radio, SX_REG_RX_CONFIG, SX_RX_CONFIG_MANUAL);
  write_reg(radio, SX_REG_LNA, SX_LNA_GAIN_MAX);
  write_reg(radio, SX_REG_RSSI_CONFIG, SX_RSSI_SMOOTHING_64);
  this->apply_tuning_();                           // returns the chip to receive
  write_reg(radio, SX_REG_AFC_FEI, SX_AFC_CLEAR);  // drop any offset the chip measured before this point

  this->manual_rx_ = (read_reg(radio, SX_REG_RX_CONFIG) & SX_RX_CONFIG_MASK) == SX_RX_CONFIG_MANUAL;
}

// How far from the configured frequency the radio is tuned for a tuning figure. The figures are kept on the
// LEGACY scale, in flash too, so that a board keeps its tuning when it changes format. What the log and the
// sensor show is this: where the radio is.
float AclaraStar::radio_offset_(float tune_hz) const {
  return tune_hz - (this->format_ == FORMAT_FAST ? FAST_BELOW_LEGACY_HZ : 0.0f);
}

// Writes the configured frequency plus the tuning offset.
void AclaraStar::apply_tuning_() {
  auto *radio = this->parent_;
  const float hz = this->radio_offset_(this->tune_hz_);
  const uint32_t frf = this->base_frf_ + (int32_t) lroundf(hz / SX_FSTEP_HZ);
  radio->set_mode_standby();
  write_reg(radio, SX_REG_FRF_MSB, frf >> 16);
  write_reg(radio, SX_REG_FRF_MSB + 1, frf >> 8);
  write_reg(radio, SX_REG_FRF_MSB + 2, frf);
  radio->set_mode_rx();
  this->tune_applied_hz_ = this->tune_hz_;
#ifdef USE_SENSOR
  if (this->tuning_offset_sensor_ != nullptr)
    this->tuning_offset_sensor_->publish_state(lroundf(hz));
#endif
}

// Keeps the tuning in use for the next start, unless what is in flash is close to it.
void AclaraStar::save_tuning_() {
  const auto save = (int32_t) lroundf(this->tune_applied_hz_);
  if (std::abs(save - this->tune_saved_hz_) < TUNE_SAVE_HZ)
    return;
  this->tune_saved_hz_ = save;
  this->tune_pref_.save(&save);
}

// FAST only. Called at the end of a carrier in which the chip matched the sync word: each reading taken before
// the match votes for a step up or down, or for none if it is on target.
void AclaraStar::track_fast_tuning_() {
  int votes = 0;
  for (uint8_t i = 0; i < this->fei_count_; i++) {
    if ((this->fei_before_ & (1U << i)) == 0 || std::abs(this->fei_[i]) > FAST_TUNE_FAR_HZ)
      continue;
    if (this->fei_[i] > FAST_TUNE_DEAD_HZ) {
      votes++;
    } else if (this->fei_[i] < -FAST_TUNE_DEAD_HZ) {
      votes--;
    }
  }
  if (votes == 0)
    return;
  const float step = votes > 0 ? FAST_TUNE_STEP_HZ : -FAST_TUNE_STEP_HZ;
  if (std::abs(this->tune_hz_ + step) > TUNE_LIMIT_HZ)
    return;
  this->tune_hz_ += step;
  if (std::abs(this->tune_hz_ - this->tune_applied_hz_) < FAST_RETUNE_HZ)
    return;
  ESP_LOGD(TAG, "Tuning offset %+d Hz (was %+d), from FAST bursts", (int) this->radio_offset_(this->tune_hz_),
           (int) this->radio_offset_(this->tune_applied_hz_));
  this->apply_tuning_();
  this->save_tuning_();
}

// Called at the end of a carrier that looks like a LEGACY message, with the
// chip's frequency error readings from it. The first few carriers set the
// offset quickly; after that each one nudges it, which follows the crystal as
// it warms and ages without chasing the spread between meters. Anything that
// is on the air for as long as a LEGACY message gets here, meter or not.
void AclaraStar::track_tuning_() {
  // The first and last readings can include the edges of the carrier.
  int16_t *first = this->fei_ + 1;
  const int n = this->fei_count_ - 2;
  std::sort(first, first + n);
  // The readings are against where the chip is tuned, which for FAST is not where LEGACY carriers are.
  const int32_t error = first[n / 2] - (this->format_ == FORMAT_FAST ? (int32_t) FAST_BELOW_LEGACY_HZ : 0);
  if (std::abs(this->tune_hz_ + error) > TUNE_LIMIT_HZ)
    return;
  this->tune_hz_ += error * (this->tune_count_ < 3 ? 0.6f : 0.15f);
  if (this->tune_count_ < 255)
    this->tune_count_++;
  if (std::abs(this->tune_hz_ - this->tune_applied_hz_) < TUNE_STEP_HZ)
    return;
  ESP_LOGD(TAG, "Tuning offset %+d Hz (was %+d; this carrier was %+d Hz off)",
           (int) this->radio_offset_(this->tune_hz_), (int) this->radio_offset_(this->tune_applied_hz_), (int) error);
  this->apply_tuning_();
  this->save_tuning_();
}

// Polls the chip for three things the sx127x component does not give:
//   - The level of each message. The sx127x component reports no RSSI in FSK
//     mode, and by the time it hands over a packet the meter has stopped sending, so the
//     level is read while the chip is between the sync word and the last byte.
//   - A log of every carrier on the channel, decoded or not, which tells a deaf
//     radio from a quiet channel.
//   - The frequency error readings that track_tuning_ uses.
void AclaraStar::loop() {
  auto *radio = this->parent_;
  const uint32_t now = App.get_loop_component_start_time();
  const float rssi = read_reg(radio, SX_REG_RSSI_VALUE) / -2.0f;
  const bool sync = read_reg(radio, SX_REG_IRQ_FLAGS1) & SX_IRQ1_SYNC_ADDRESS_MATCH;
  if (sync && std::isnan(this->packet_rssi_))
    this->packet_rssi_ = rssi;

  if (std::isnan(this->floor_))
    this->floor_ = rssi;
  const bool above = rssi > this->floor_ + CARRIER_DB;
  if (!this->carrier_) {
    if (!above) {
      this->floor_ += (rssi - this->floor_) * 0.02f;
      return;
    }
    this->carrier_ = true;
    this->carrier_sync_ = false;
    this->carrier_start_ = now;
    this->carrier_peak_ = rssi;
    this->fei_count_ = 0;
    this->fei_before_ = 0;
  }
  if (above) {
    this->carrier_last_ = now;
    this->carrier_peak_ = std::max(this->carrier_peak_, rssi);
    this->carrier_sync_ |= sync;
    if (this->fei_count_ < FEI_READINGS) {
      int16_t fei = (int16_t) ((read_reg(radio, SX_REG_FEI_MSB) << 8) | read_reg(radio, SX_REG_FEI_LSB));
      // The flag is read after the reading: if it is still clear, the reading was taken before the sync word.
      // Once it has been set in this carrier nothing counts as before it; the flag goes away with the packet.
      const bool matched = read_reg(radio, SX_REG_IRQ_FLAGS1) & SX_IRQ1_SYNC_ADDRESS_MATCH;
      if (!this->carrier_sync_ && !matched)
        this->fei_before_ |= 1U << this->fei_count_;
      this->carrier_sync_ |= matched;
#ifdef ACLARA_STAR_FEI_LOG
      this->fei_log_ms_[this->fei_count_] = std::min<uint32_t>(now - this->carrier_start_, 255);
#endif
      this->fei_[this->fei_count_++] = (int16_t) (fei * SX_FSTEP_HZ);
    }
    if (now - this->carrier_start_ > CARRIER_MAX_MS) {
      ESP_LOGD(TAG, "Level has stayed at %.1f dBm: taking it as the new noise floor", rssi);
      this->floor_ = rssi;
      this->carrier_ = false;
    }
  } else if (now - this->carrier_last_ > CARRIER_GAP_MS) {
    const uint32_t ms = this->carrier_last_ - this->carrier_start_;
    // VERBOSE: next to a busy transmitter there is one of these every second or two
    ESP_LOGV(TAG, "Carrier: %.1f dBm (floor %.1f), about %u ms, %s", this->carrier_peak_, this->floor_, (unsigned) ms,
             this->carrier_sync_ ? "sync matched" : "no sync");
    this->carrier_ = false;
#ifdef ACLARA_STAR_FEI_LOG
    this->fei_log_dump_();  // before the tuning can move
#endif
    if (this->format_ == FORMAT_FAST) {
      // A FAST build that has matched a sync word tunes from such bursts only. Other carriers are not all
      // meters: a strong transmitter on a nearby frequency looks the same, and would pull the tuning to itself.
      if (this->carrier_sync_) {
        this->tune_sync_ms_ = now;
        if (!this->tune_by_sync_)
          ESP_LOGD(TAG, "Sync word matched: tuning from FAST bursts from here on");
        this->tune_by_sync_ = true;
        this->track_fast_tuning_();
        return;
      }
      if (this->tune_by_sync_ && now - this->tune_sync_ms_ > FAST_TUNE_LOST_MS) {
        ESP_LOGW(TAG, "No sync word for a day: tuning from carriers as long as a LEGACY message again");
        this->tune_by_sync_ = false;
      }
      if (this->tune_by_sync_)
        return;
    }
    if (ms >= TUNE_MIN_MS && ms <= TUNE_MAX_MS && this->fei_count_ >= TUNE_MIN_READINGS)
      this->track_tuning_();
  }
}

#ifdef ACLARA_STAR_FEI_LOG
// Called when a carrier has ended. For one in which the chip matched the sync word, logs the readings taken
// before the match and those after it as "<ms into the carrier>:<Hz>", and what the packet's balance of ones
// and zeros adds to a reading taken in the data. All readings are against where the radio is tuned now.
void AclaraStar::fei_log_dump_() {
  if (!this->carrier_sync_)
    return;
  char before[160] = "none";
  char after[160] = "none";
  size_t before_used = 0, after_used = 0;
  for (uint8_t i = 0; i < this->fei_count_; i++) {
    if (this->fei_before_ & (1U << i)) {
      before_used += snprintf(before + before_used, sizeof(before) - before_used, "%s%u:%+d", before_used ? " " : "",
                              (unsigned) this->fei_log_ms_[i], (int) this->fei_[i]);
      before_used = std::min(before_used, sizeof(before) - 1);
    } else {
      after_used += snprintf(after + after_used, sizeof(after) - after_used, "%s%u:%+d", after_used ? " " : "",
                             (unsigned) this->fei_log_ms_[i], (int) this->fei_[i]);
      after_used = std::min(after_used, sizeof(after) - 1);
    }
  }
  const float tuned = this->radio_offset_(this->tune_applied_hz_);
  if (this->fei_log_packet_bits_ != 0 && millis() - this->fei_log_packet_ms_ < FEI_LOG_PACKET_MS) {
    const float ones = (float) this->fei_log_packet_ones_ / this->fei_log_packet_bits_;
    ESP_LOGD(TAG, "FEI log: before sync %s; after %s; packet %u ones in %u bits, which adds %+d Hz; radio tuned %+d Hz",
             before, after, (unsigned) this->fei_log_packet_ones_, (unsigned) this->fei_log_packet_bits_,
             (int) lroundf(FEI_LOG_DEVIATION_HZ * (2.0f * ones - 1.0f)), (int) tuned);
  } else {
    ESP_LOGD(TAG, "FEI log: before sync %s; after %s; no packet; radio tuned %+d Hz", before, after, (int) tuned);
  }
  this->fei_log_packet_bits_ = 0;
}
#endif
#elif defined(ACLARA_STAR_SX126X_AS_CONFIGURED)
// The radio stays as the sx126x component configured it: its normal receive gain, and for 462.4125 MHz its image
// calibration for 470-510 MHz.
void AclaraStar::tune_radio_() {}
#else
// Two settings that the sx126x component does not offer:
// image calibration for 456-468 MHz (for 462.4125 MHz it picks the 470-510 MHz
// band) and boosted receive gain. The chip is given fixed delays instead
// of watching BUSY, which belongs to the sx126x component.
void AclaraStar::tune_radio_() {
  auto *radio = this->parent_;
  radio->set_mode_standby(sx126x::STDBY_XOSC);
  delay(2);

  radio->enable();
  radio->write_byte(sx126x::RADIO_CALIBRATEIMAGE);
  radio->write_byte(SX_IMAGE_CAL_FREQ1);
  radio->write_byte(SX_IMAGE_CAL_FREQ2);
  radio->disable();
  delay(10);

  radio->enable();
  radio->write_byte(sx126x::RADIO_WRITE_REGISTER);
  radio->write_byte(SX_REG_RX_GAIN >> 8);
  radio->write_byte(SX_REG_RX_GAIN & 0xFF);
  radio->write_byte(SX_RX_GAIN_BOOSTED);
  radio->disable();
  delay(1);

  radio->enable();
  radio->write_byte(sx126x::RADIO_READ_REGISTER);
  radio->write_byte(SX_REG_RX_GAIN >> 8);
  radio->write_byte(SX_REG_RX_GAIN & 0xFF);
  radio->write_byte(0x00);
  this->boosted_gain_ = radio->transfer_byte(0x00) == SX_RX_GAIN_BOOSTED;
  radio->disable();
  delay(1);

  radio->set_mode_rx();
}
#endif

void AclaraStar::dump_config() {
#ifdef USE_ACLARA_STAR_SX127X
  ESP_LOGCONFIG(TAG,
                "Aclara STAR (receive only):\n"
                "  Format: %s\n"
                "  Fixed Rx gain, no AFC: %s\n"
                "  Tuning offset: %+d Hz%s%s",
                this->format_ == FORMAT_FAST ? "FAST" : "LEGACY", YESNO(this->manual_rx_),
                (int) this->radio_offset_(this->tune_applied_hz_),
                this->tune_count_ < 3 ? " (still being measured)" : "",
                this->tune_by_sync_ ? ", tuned from FAST bursts" : "");
#else
  ESP_LOGCONFIG(TAG,
                "Aclara STAR (receive only):\n"
                "  Format: %s\n"
                "  Boosted Rx gain: %s",
                this->format_ == FORMAT_FAST ? "FAST" : "LEGACY",
#ifdef ACLARA_STAR_SX126X_AS_CONFIGURED
                "NO (cannot be set with ESPHome 2026.12 or later)");
#else
                YESNO(this->boosted_gain_));
#endif
#endif
#ifdef ACLARA_STAR_FEI_LOG
  ESP_LOGCONFIG(TAG, "  Frequency error log: ON (experimental)");
#endif
  if (this->has_meter_id_) {
    ESP_LOGCONFIG(TAG, "  Meter ID: %" PRIu32 "%s", this->meter_id_,
                  this->format_ == FORMAT_FAST ? "" : " (as sent: the low 24 bits of the printed ID)");
  } else {
    ESP_LOGCONFIG(TAG, "  Meter ID: none (all meters are only logged)");
  }
  if (this->has_reading_) {
    ESP_LOGCONFIG(TAG, "  Last reading: %" PRIu32 " (epoch %" PRIu32 ")", this->reading_, this->reading_epoch_);
  }
#ifdef USE_SENSOR
  LOG_SENSOR("  ", "Reading", this->reading_sensor_);
  LOG_SENSOR("  ", "RSSI", this->rssi_sensor_);
  LOG_SENSOR("  ", "Battery", this->battery_sensor_);
  LOG_SENSOR("  ", "Message Count", this->message_count_sensor_);
  LOG_SENSOR("  ", "Last Seen", this->last_seen_sensor_);
  LOG_SENSOR("  ", "Neighborhood Consumption", this->neighborhood_sensor_);
  LOG_SENSOR("  ", "Tuning Offset", this->tuning_offset_sensor_);
#endif
#ifdef USE_TEXT_SENSOR
  LOG_TEXT_SENSOR("  ", "Strongest Meter", this->strongest_meter_text_sensor_);
#endif
}

void AclaraStar::on_packet(const std::vector<uint8_t> &packet, float rssi, float snr) {
#ifdef USE_ACLARA_STAR_SX127X
  rssi = this->packet_rssi_;  // NAN if loop() did not run during the message
  this->packet_rssi_ = NAN;
  this->carrier_sync_ = true;
#endif
#ifdef ACLARA_STAR_FEI_LOG
  // How far from balanced the bits after the sync word were, CRC good or not
  uint16_t ones = 0;
  for (uint8_t byte : packet)
    ones += __builtin_popcount(byte);
  this->fei_log_packet_ones_ = ones;
  this->fei_log_packet_bits_ = packet.size() * 8;
  this->fei_log_packet_ms_ = millis();
#endif
  const bool fast = this->format_ == FORMAT_FAST;
  const size_t want = fast ? FAST_BYTES : LEGACY_BYTES;
  if (packet.size() != want) {
    ESP_LOGW(TAG, "Unexpected packet length %u (want %u): check the radio's payload_length", (unsigned) packet.size(),
             (unsigned) want);
    return;
  }
  if (fast) {
    this->on_fast_(packet, rssi);
  } else {
    this->on_legacy_(packet, rssi);
  }
}

// The clock as UTC epoch seconds, or 0 if there is none or it is not set.
uint32_t AclaraStar::now_epoch_() {
#ifdef USE_TIME
  if (this->time_ != nullptr) {
    auto now = this->time_->now();
    if (now.is_valid())
      return now.timestamp;
  }
#endif
  return 0;
}

// Days from 1970-01-01 to a date (Howard Hinnant's days_from_civil).
static int32_t days_from_civil(int32_t y, uint32_t m, uint32_t d) {
  y -= m <= 2;
  const int32_t era = (y >= 0 ? y : y - 399) / 400;
  const uint32_t yoe = y - era * 400;
  const uint32_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int32_t) doe - 719468;
}

// Turns the configured meter's usage history into the register at each clock hour and hands it to on_history.
// Does nothing when there is no on_history automation.
// usage: `periods` values, newest first, each period_s seconds long; the newest ended at `end` (UTC epoch).
// The register is known at the period edges and taken to rise evenly inside a period.
void AclaraStar::fire_history_(uint32_t reading, const uint8_t *usage, int periods, uint32_t end, uint32_t period_s) {
  static constexpr uint32_t HOUR = 3600;
  if (!this->has_history_ || end == 0)
    return;
  const uint32_t oldest = end - periods * period_s;
  const uint32_t first = (oldest + HOUR - 1) / HOUR * HOUR;  // first clock hour boundary inside the history
  double hourly[HISTORY_MAX_HOURS];                          // newest first
  size_t hours = 0;
  int i = 0;                // the period that holds the boundary: it runs from end - (i + 1) periods to end - i periods
  double at_end = reading;  // the register at the end of period i
  for (uint32_t hour = end / HOUR * HOUR; hour >= first && hours < HISTORY_MAX_HOURS; hour -= HOUR) {
    while (i < periods - 1 && hour < end - (i + 1) * period_s)
      at_end -= usage[i++];
    hourly[hours++] = at_end - usage[i] * (double) (end - i * period_s - hour) / period_s;
  }
  if (hours == 0)
    return;
  char totals[HISTORY_MAX_HOURS * 15];  // up to "4294967295.00" and a comma each
  size_t pos = 0;
  for (size_t h = hours; h-- > 0;)
    pos = buf_append_printf(totals, sizeof(totals), pos, "%.2f%s", hourly[h], h ? "," : "");
  ESP_LOGD(TAG, "History from epoch %" PRIu32 ", hourly: %s", first - HOUR, totals);
  // The automation takes a std::string: the one allocation here, a few times a day.
  this->history_trigger_.trigger(this->meter_id_, first - HOUR, std::string(totals, pos));
}

void AclaraStar::on_legacy_(const std::vector<uint8_t> &packet, float rssi) {
  LegacyMessage m;
  if (!decode_legacy(packet.data(), m)) {
    char hex[format_hex_size(LEGACY_BYTES)];
    ESP_LOGD(TAG, "CRC failed (%u chip errors, %.1f dBm): %s", m.chip_errors, rssi, format_hex_to(hex, packet));
    return;
  }

  char usage[LEGACY_USAGE_HOURS * 4 + 1];  // up to 3 digits and a comma each
  format_usage(usage, sizeof(usage), m.usage, LEGACY_USAGE_HOURS);

  // The meanings of model and battery are inferred.
  ESP_LOGI(TAG, "%s %" PRIu32 ": reading %" PRIu32 ", model? %u, battery? %u, usage (newest first) %s, %.1f dBm%s",
           this->who_(m.id), m.id, m.reading, m.model, m.battery, usage, rssi, m.corrected_chips ? ", repaired" : "");
#ifdef USE_SENSOR
  this->note_usage_(m.id, m.usage);
#endif
  this->handle_message_(true, m.id, true, m.reading, m.battery, rssi);
  // A legacy meter has no clock in its message. It sends when it takes the reading, so its history ends now.
  if (this->is_mine_(m.id))
    this->fire_history_(m.reading, m.usage, LEGACY_USAGE_HOURS, this->now_epoch_(), LEGACY_PERIOD_S);
}

void AclaraStar::on_fast_(const std::vector<uint8_t> &packet, float rssi) {
  FastMessage m;
  char hex[format_hex_size(FAST_BYTES)];
  if (!decode_fast(packet.data(), m)) {
    ESP_LOGD(TAG, "CRC failed (%.1f dBm): %s", rssi, format_hex_to(hex, packet));
    return;
  }
  const char *repaired = m.corrected_bits ? ", repaired" : "";

  if (m.has_reading) {
    char usage[FAST_USAGE_HOURS * 3 + 1];  // up to 2 digits and a comma each
    format_usage(usage, sizeof(usage), m.usage, FAST_USAGE_HOURS);
    char clock[32] = "unknown";
    if (m.has_clock)
      snprintf(clock, sizeof(clock), "%04u-%02u-%02u %02u:00 UTC", m.year, m.month, m.day, m.hour);
    ESP_LOGI(TAG,
             "%s %" PRIu32 ": reading %" PRIu32 "%s, port %u, meter clock %s, battery? %u, usage (newest first) %s, "
             "%.1f dBm%s",
             this->who_(m.id), m.id, m.reading, m.flag ? " (flag bit set)" : "", m.port, clock, m.battery, usage, rssi,
             repaired);
  } else if (m.has_id) {
    ESP_LOGI(TAG, "%s %" PRIu32 ": reading layout not known, %.1f dBm%s: %s", this->who_(m.id), m.id, rssi, repaired,
             format_hex_to(hex, m.bytes, m.length));
  } else {
    ESP_LOGI(TAG, "%s message, %.1f dBm%s: %s", m.type == FAST_TYPE_SHORT ? "Short" : "Unknown", rssi, repaired,
             format_hex_to(hex, m.bytes, m.length));
  }
  // A second port is a second register; only port 1 feeds the sensors.
#ifdef USE_SENSOR
  if (m.has_reading && m.port == 1)
    this->note_usage_(m.id, m.usage);
#endif
  this->handle_message_(m.has_id, m.id, m.has_reading && m.port == 1, m.reading, m.battery, rssi);
  // A fast meter stamps the hour of its reading and sends up to six hours later.
  if (m.has_id && this->is_mine_(m.id) && m.has_reading && m.port == 1 && m.has_clock) {
    const uint32_t end = days_from_civil(m.year, m.month, m.day) * 86400UL + m.hour * 3600UL;
    this->fire_history_(m.reading, m.usage, FAST_USAGE_HOURS, end, FAST_PERIOD_S);
  }
}

#ifdef USE_SENSOR
// Records a meter's newest hourly usage for the neighborhood consumption sensor.
// usage: hourly values, newest first, at least NEIGHBOR_HOURS of them.
void AclaraStar::note_usage_(uint32_t id, const uint8_t *usage) {
  if (!this->neighbors_)
    return;
  const uint32_t now = millis();
  Neighbor *slot = nullptr;
  for (size_t i = 0; i < NEIGHBORS; i++) {
    Neighbor &n = this->neighbors_[i];
    if (n.used && n.id == id) {
      slot = &n;
      break;
    }
    // Otherwise a free entry, or failing that the one heard longest ago.
    if (slot == nullptr || (slot->used && (!n.used || now - n.heard_ms > now - slot->heard_ms)))
      slot = &n;
  }
  uint16_t sum = 0;
  for (int h = 0; h < NEIGHBOR_HOURS; h++)
    sum += usage[h];
  *slot = {id, now, sum, true};
  this->publish_neighborhood_();
}

// Adds up every meter's average hourly usage, weighted by how long ago it was heard.
void AclaraStar::publish_neighborhood_() {
  const uint32_t now = millis();
  float total = 0;
  unsigned meters = 0;
  for (size_t i = 0; i < NEIGHBORS; i++) {
    Neighbor &n = this->neighbors_[i];
    if (!n.used)
      continue;
    const uint32_t age = now - n.heard_ms;  // right across a millis() rollover, as entries are dropped after 12 hours
    if (age >= NEIGHBOR_HOLD_MS + NEIGHBOR_FADE_MS) {
      n.used = false;
      continue;
    }
    const float weight = age <= NEIGHBOR_HOLD_MS ? 1.0f : 1.0f - (float) (age - NEIGHBOR_HOLD_MS) / NEIGHBOR_FADE_MS;
    total += weight * n.usage / NEIGHBOR_HOURS;
    meters++;
  }
  // Only on a visible change: the figure is constant most of the time.
  if (!std::isnan(this->neighborhood_published_) && fabsf(total - this->neighborhood_published_) < 0.005f)
    return;
  this->neighborhood_published_ = total;
  ESP_LOGD(TAG, "Neighborhood consumption %.2f CCF/h from %u meters", total, meters);
  this->neighborhood_sensor_->publish_state(total);
}
#endif

// Everything that does not depend on the format. Called for every message with a valid CRC.
// battery: the raw value thought to be battery voltage.
void AclaraStar::handle_message_(bool has_id, uint32_t id, bool has_reading, uint32_t reading, uint8_t battery,
                                 float rssi) {
  this->message_count_++;
#ifdef USE_SENSOR
  if (this->message_count_sensor_ != nullptr)
    this->message_count_sensor_->publish_state(this->message_count_);
#endif
  this->message_trigger_.trigger();
  if (!has_id)
    return;

  uint32_t epoch = 0;  // 0 = clock not set
#ifdef USE_TIME
  if (this->time_ != nullptr) {
    auto now = this->time_->now();
    if (now.is_valid())
      epoch = now.timestamp;
  }
#endif

  this->has_last_ = true;
  this->last_id_ = id;
  this->last_has_reading_ = has_reading;
  this->last_reading_ = reading;
  this->last_rssi_ = rssi;
  this->last_epoch_ = epoch;

  // Strongest message since boot, from any meter (the configured one included).
  if (!std::isnan(rssi) && (std::isnan(this->strongest_rssi_) || rssi > this->strongest_rssi_)) {
    this->strongest_rssi_ = rssi;
#ifdef USE_TEXT_SENSOR
    if (this->strongest_meter_text_sensor_ != nullptr) {
      char text[32];
      snprintf(text, sizeof(text), "%" PRIu32 " @ %.1f dBm", id, rssi);
      this->strongest_meter_text_sensor_->publish_state(text);
    }
#endif
  }

  if (!this->is_mine_(id) || !has_reading)
    return;

  this->has_reading_ = true;
  this->reading_ = reading;
  this->reading_epoch_ = epoch;
#ifdef USE_TIME
  if (this->time_ != nullptr && epoch == 0) {
    // Clock not set yet: note when the message came in and fill in the time later.
    this->pending_ms_ = millis();
    this->set_interval(TIME_INTERVAL, TIME_POLL_MS, [this]() { this->resolve_pending_time_(); });
  } else {
    this->cancel_interval(TIME_INTERVAL);  // an earlier reading may still be waiting for the clock
  }
#endif

#ifdef USE_SENSOR
  if (this->reading_sensor_ != nullptr)
    this->reading_sensor_->publish_state(reading);
  if (this->rssi_sensor_ != nullptr)
    this->rssi_sensor_->publish_state(rssi);
  if (this->battery_sensor_ != nullptr)
    this->battery_sensor_->publish_state(battery);
  if (this->last_seen_sensor_ != nullptr && this->reading_epoch_ != 0)
    this->last_seen_sensor_->publish_state(this->reading_epoch_);
#endif
  this->save_();
}

#ifdef USE_TIME
// Runs on the TIME_INTERVAL poll, which exists only while a reading is waiting for the clock.
void AclaraStar::resolve_pending_time_() {
  auto now = this->time_->now();
  if (!now.is_valid())
    return;
  this->cancel_interval(TIME_INTERVAL);
  this->reading_epoch_ = now.timestamp - (millis() - this->pending_ms_) / 1000;
#ifdef USE_SENSOR
  if (this->last_seen_sensor_ != nullptr)
    this->last_seen_sensor_->publish_state(this->reading_epoch_);
#endif
  this->save_();
}
#endif

// Only the last reading of the configured meter is stored (a few writes a day).
void AclaraStar::save_() {
  Saved saved{this->meter_id_, this->reading_, this->reading_epoch_};
  this->pref_.save(&saved);
}

}  // namespace esphome::aclara_star

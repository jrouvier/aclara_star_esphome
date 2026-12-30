#pragma once

#include "esphome/core/defines.h"

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_ACLARA_STAR_SX127X
#include "esphome/components/sx127x/sx127x.h"
#else
#include "esphome/components/sx126x/sx126x.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

namespace esphome::aclara_star {

enum AclaraFormat : uint8_t { FORMAT_LEGACY, FORMAT_FAST };

// The radio is an sx126x (sx126x_id) or an sx127x (sx127x_id); the YAML picks one per build.
#ifdef USE_ACLARA_STAR_SX127X
using Radio = sx127x::SX127x;
using RadioListener = sx127x::SX127xListener;
#else
using Radio = sx126x::SX126x;
using RadioListener = sx126x::SX126xListener;
#endif

// Receives Aclara STAR meter messages through a radio that the YAML has put in
// FSK mode for one of the two formats:
//   LEGACY  2400 chip/s, sync CC CC CC D2, 39-byte packets
//   FAST    7231.5 bit/s, sync 55 D2 B4, 26-byte packets
// Receive only: this component never asks the radio to transmit.
class AclaraStar final : public Component, public RadioListener, public Parented<Radio> {
 public:
  void setup() override;
#ifdef USE_ACLARA_STAR_SX127X
  void loop() override;
#endif
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::PROCESSOR - 10.0f; }  // after the radio
  void on_packet(const std::vector<uint8_t> &packet, float rssi, float snr) override;

  void set_format(AclaraFormat format) { this->format_ = format; }
  void set_meter_id(uint32_t id) {
    this->meter_id_ = id;
    this->has_meter_id_ = true;
  }
#ifdef USE_TIME
  void set_time(time::RealTimeClock *time) { this->time_ = time; }
#endif
#ifdef USE_SENSOR
  void set_reading_sensor(sensor::Sensor *s) { this->reading_sensor_ = s; }
  void set_rssi_sensor(sensor::Sensor *s) { this->rssi_sensor_ = s; }
  void set_message_count_sensor(sensor::Sensor *s) { this->message_count_sensor_ = s; }
  void set_last_seen_sensor(sensor::Sensor *s) { this->last_seen_sensor_ = s; }
  void set_battery_sensor(sensor::Sensor *s) { this->battery_sensor_ = s; }
  void set_neighborhood_consumption_sensor(sensor::Sensor *s) { this->neighborhood_sensor_ = s; }
  void set_tuning_offset_sensor(sensor::Sensor *s) { this->tuning_offset_sensor_ = s; }  // sx127x only
#endif
#ifdef USE_TEXT_SENSOR
  void set_strongest_meter_text_sensor(text_sensor::TextSensor *s) { this->strongest_meter_text_sensor_ = s; }
#endif

  // Every message from the configured meter: its ID as sent, the start of the first clock hour (UTC epoch), and
  // the register at the end of that hour and each one after it, comma-separated.
  Trigger<uint32_t, uint32_t, std::string> *get_history_trigger() { return &this->history_trigger_; }
  void set_has_history(bool has_history) { this->has_history_ = has_history; }
  Trigger<> *get_message_trigger() { return &this->message_trigger_; }  // every message with a valid CRC, any meter

  // For display lambdas.
  uint32_t get_message_count() const { return this->message_count_; }  // since boot, any meter, CRC ok
  bool has_reading() const { return this->has_reading_; }
  uint32_t get_reading() const { return this->reading_; }
  uint32_t get_reading_epoch() const { return this->reading_epoch_; }  // 0 = clock was not set
  // The most recent message from any meter, since boot.
  bool has_last() const { return this->has_last_; }
  uint32_t get_last_id() const { return this->last_id_; }
  bool last_has_reading() const { return this->last_has_reading_; }
  uint32_t get_last_reading() const { return this->last_reading_; }
  float get_last_rssi() const { return this->last_rssi_; }
  uint32_t get_last_epoch() const { return this->last_epoch_; }  // 0 = clock was not set

 protected:
  // One meter's share of the neighborhood consumption sensor.
  struct Neighbor {
    uint32_t id;
    uint32_t heard_ms;  // millis() when its latest message came in
    uint16_t usage;     // sum of its six newest hourly values
    bool used;
  };
  static constexpr size_t NEIGHBORS = 256;

  struct Saved {
    uint32_t meter_id;
    uint32_t reading;
    uint32_t epoch;
  };

  void tune_radio_();
#ifdef USE_ACLARA_STAR_SX127X
  void apply_tuning_();
  float radio_offset_(float tune_hz) const;
  void save_tuning_();
  void track_tuning_();
  void track_fast_tuning_();
#endif
#ifdef ACLARA_STAR_FEI_LOG
  void fei_log_dump_();
#endif
  void on_legacy_(const std::vector<uint8_t> &packet, float rssi);
  void on_fast_(const std::vector<uint8_t> &packet, float rssi);
  bool is_mine_(uint32_t id) const { return this->has_meter_id_ && id == this->meter_id_; }
  const char *who_(uint32_t id) const { return this->is_mine_(id) ? "Meter" : "Other meter"; }  // log label
  void handle_message_(bool has_id, uint32_t id, bool has_reading, uint32_t reading, uint8_t battery, float rssi);
#ifdef USE_SENSOR
  void note_usage_(uint32_t id, const uint8_t *usage);
  void publish_neighborhood_();
#endif
  void fire_history_(uint32_t reading, const uint8_t *usage, int periods, uint32_t end, uint32_t period_s);
  uint32_t now_epoch_();
  void save_();
#ifdef USE_TIME
  void resolve_pending_time_();

  time::RealTimeClock *time_{nullptr};
#endif
#ifdef USE_SENSOR
  sensor::Sensor *reading_sensor_{nullptr};
  sensor::Sensor *rssi_sensor_{nullptr};
  sensor::Sensor *message_count_sensor_{nullptr};
  sensor::Sensor *last_seen_sensor_{nullptr};
  sensor::Sensor *battery_sensor_{nullptr};
  sensor::Sensor *neighborhood_sensor_{nullptr};
  sensor::Sensor *tuning_offset_sensor_{nullptr};
  std::unique_ptr<Neighbor[]> neighbors_;  // NEIGHBORS entries; only allocated when the sensor is configured
  float neighborhood_published_{NAN};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *strongest_meter_text_sensor_{nullptr};
#endif
  ESPPreferenceObject pref_;
  Trigger<> message_trigger_;
  Trigger<uint32_t, uint32_t, std::string> history_trigger_;

  uint32_t meter_id_{0};
  uint32_t message_count_{0};  // RAM only, never written to flash
  uint32_t reading_{0};
  uint32_t reading_epoch_{0};
  uint32_t pending_ms_{0};
  float strongest_rssi_{NAN};  // strongest message since boot, any meter; RAM only
  uint32_t last_id_{0};        // most recent message, any meter; RAM only
  uint32_t last_reading_{0};
  uint32_t last_epoch_{0};
  float last_rssi_{NAN};
  AclaraFormat format_{FORMAT_LEGACY};
  bool has_meter_id_{false};
  bool has_history_{false};  // an on_history automation exists
  bool has_last_{false};
  bool last_has_reading_{false};
  bool has_reading_{false};
#ifdef USE_ACLARA_STAR_SX127X
  static constexpr uint8_t FEI_READINGS = 16;

  ESPPreferenceObject tune_pref_;
  float packet_rssi_{NAN};  // taken while the message is still on the air; NAN = not taken
  float floor_{NAN};        // slow average of the level while nothing is on the air
  float carrier_peak_{NAN};
  float tune_hz_{0};          // measured crystal error on the LEGACY scale; see radio_offset_
  float tune_applied_hz_{0};  // what the chip is tuned with now
  uint32_t base_frf_{0};      // the configured frequency, as the chip's register value
  uint32_t carrier_start_{0};
  uint32_t carrier_last_{0};
  int16_t fei_[FEI_READINGS];  // frequency error readings from the current carrier, Hz
  uint32_t tune_sync_ms_{0};   // when a carrier last had the sync word in it, or the start
  int32_t tune_saved_hz_{0};   // what is in flash
  uint16_t fei_before_{0};     // bit i: fei_[i] was read before the chip matched the sync word
  uint8_t fei_count_{0};
  uint8_t tune_count_{0};     // carriers that have gone into tune_hz_, saturating
  bool tune_by_sync_{false};  // FAST only: tuned from bursts with the sync word in them, and from nothing else
  bool carrier_{false};
  bool carrier_sync_{false};
  bool manual_rx_{false};
#ifdef ACLARA_STAR_FEI_LOG
  // For the frequency error log (log_frequency_error)
  uint32_t fei_log_packet_ms_{0};  // when the newest packet came in
  uint16_t fei_log_packet_ones_{0};
  uint16_t fei_log_packet_bits_{0};   // 0: no packet since the last carrier in the log
  uint8_t fei_log_ms_[FEI_READINGS];  // when fei_[i] was read, in ms after the carrier was first seen
#endif
#else
  bool boosted_gain_{false};
#endif
};

}  // namespace esphome::aclara_star

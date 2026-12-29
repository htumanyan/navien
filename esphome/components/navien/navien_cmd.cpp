#include <string.h>

#include "navien_bus.h"
#include "navien_device.h"

namespace esphome {
namespace navien {

NavienCmdBase::NavienCmdBase(NAVIEN_STATE *state) : state_(state) {
}

bool NavienCmdBase::send(NavienBusI &bus, uint8_t sys_type) {
  uint8_t len = 0;
  uint8_t *packet = this->get_packet(len, sys_type);
  if (packet == nullptr)
    return false;
  if (len <= HDR_SIZE || len > 64)
    return true;
  if (packet_checksum_precomputed_)
    bus.send_raw(packet, len);
  else
    bus.send(packet, len);
  return true;
}

void NavienCmdBase::reset(const uint8_t *packet, uint8_t target, uint8_t attempts, bool checksum_precomputed) {
  memcpy(packet_, packet, sizeof(packet_));
  target_ = target;
  attempts_ = attempts;
  sent_count_ = 0;
  sent_ = false;
  report_count_ = 0;
  checksum_precomputed_ = checksum_precomputed;
  packet_checksum_precomputed_ = false;
}

uint8_t *NavienCmdBase::get_packet(uint8_t &len, uint8_t sys_type) {
  if (sent_count_ >= attempts_) {
    len = 0;
    return nullptr;
  }
  len = sizeof(packet_);
  water_at_send_ = state_->water_revision;
  gas_at_send_ = state_->gas_revision;
  if (!sent_) first_sent_packet_ = state_->packet_revision;
  sent_ = true;
  report_count_ = 0;
  observed_water_ = water_at_send_;
  observed_gas_ = gas_at_send_;
  ++sent_count_;
  packet_checksum_precomputed_ = checksum_precomputed_ && sys_type == SYS_TYPE_NPE;
  packet_[offsetof(HEADER, sys_type)] = sys_type;
  return packet_;
}

bool NavienCmdBase::timed_out() const {
  return sent_ && sent_count_ >= attempts_ && report_count_ >= 3;
}

bool NavienCmdBase::is_complete() {
  if (!sent_) return false;
  const bool gas = uses_gas();
  const uint32_t revision = gas ? state_->gas_revision : state_->water_revision;
  const uint32_t observed = gas ? observed_gas_ : observed_water_;
  if (report_valid() && revision != observed) report_count_ += revision - observed;
  observed_water_ = state_->water_revision;
  observed_gas_ = state_->gas_revision;
  return sent_count_ >= attempts_ || target_reached();
}

NavienCmdEvent::NavienCmdEvent(NAVIEN_STATE *state) : state_(state) {
  sent_count_ = 0;
  release_due_ = false;
  release_sent_ = false;
}

void NavienCmdEvent::send() {
  sent_count_ = 0;
  release_due_ = false;
  release_sent_ = false;
}

bool NavienCmdEvent::is_complete() {
  if (!sent_count_ || release_sent_) return release_sent_;
  if ((state_->water_valid && state_->water_revision != water_at_send_ && state_->hot_button_active) ||
      state_->packet_revision - first_sent_packet_ >= 900)
    release_due_ = true;
  return release_sent_;
}

bool NavienCmdEvent::send(NavienBusI &bus, uint8_t sys_type) {
  uint8_t len = 0;
  uint8_t *packet = this->get_packet(len, sys_type);
  if (packet == nullptr)
    return false;
  if (len <= HDR_SIZE || len > 64)
    return true;
  if (packet_checksum_precomputed_)
    bus.send_raw(packet, len);
  else
    bus.send(packet, len);
  return true;
}

uint8_t *NavienCmdEvent::get_packet(uint8_t &len, uint8_t sys_type) {
  if (release_due_ && !release_sent_) {
    len = sizeof(ACKNOWLEDGEMENT);
    release_sent_ = true;
    memcpy(packet_, ACKNOWLEDGEMENT, sizeof(packet_));
    packet_checksum_precomputed_ = sys_type == SYS_TYPE_NPE;
    packet_[offsetof(HEADER, sys_type)] = sys_type;
    return packet_;
  }
  if (sent_count_ >= 2) {
    len = 0;
    return nullptr;
  }
  len = sizeof(HOT_BUTTON_PRESS_CMD);
  if (!sent_count_) first_sent_packet_ = state_->packet_revision;
  water_at_send_ = state_->water_revision;
  ++sent_count_;
  memcpy(packet_, HOT_BUTTON_PRESS_CMD, sizeof(packet_));
  packet_checksum_precomputed_ = sys_type == SYS_TYPE_NPE;
  packet_[offsetof(HEADER, sys_type)] = sys_type;
  return packet_;
}

bool NavienCmdPower::target_reached() const {
  return fresh_water() && state_->power == (target_ ? POWER_ON : POWER_OFF);
}

bool NavienCmdTemperature::target_reached() const {
  if (space_heating_)
    return fresh_gas() && state_->gas.sh_set_temp * 2 == target_;
  if (!state_->gas_valid)
    return false;
  if (has_space_heating(state_->device_type))
    return fresh_gas() && state_->gas.dhw_set_temp * 2 == target_;
  switch (state_->device_type) {
    case NPE:
    case CAS_NPE:
    case NPN:
    case CAS_NPN:
    case NPE2:
    case CAS_NPE2:
    case NVW:
    case CAS_NVW:
      return state_->dhw_water_valid && fresh_water() && state_->water.dhw_set_temp * 2 == target_;
    default:
      return false;
  }
}

bool NavienCmdTemperature::uses_gas() const {
  return space_heating_ || (state_->gas_valid && has_space_heating(state_->device_type));
}

bool NavienCmdTemperature::report_valid() const {
  if (uses_gas()) return state_->gas_valid;
  if (!state_->gas_valid || !state_->water_valid || !state_->dhw_water_valid) return false;
  switch (state_->device_type) {
    case NPE:
    case CAS_NPE:
    case NPN:
    case CAS_NPN:
    case NPE2:
    case CAS_NPE2:
    case NVW:
    case CAS_NVW:
      return true;
    default:
      return false;
  }
}

bool NavienCmdRecirculation::target_reached() const {
  return fresh_water() && state_->water.scheduled_recirc_allowed == (target_ != 0);
}

bool NavienCmdBase::fresh_water() const {
  return sent_ && state_->water_valid && state_->water_revision != water_at_send_;
}

bool NavienCmdBase::fresh_gas() const {
  return sent_ && state_->gas_valid && state_->gas_revision != gas_at_send_;
}

bool NavienCmdBase::report_valid() const {
  return state_->water_valid;
}

NavienTokenCmd::NavienTokenCmd(NAVIEN_STATE *state) : NavienCmdBase(state) {
}

void NavienTokenCmd::send_packet(const uint8_t *packet, uint8_t target, uint8_t attempts,
                                 bool checksum_precomputed) {
  if (waiting_release_ || (sent_ && has_release_ && !release_sent_)) {
    replace_packet(packet, target, attempts, checksum_precomputed);
    return;
  }
  reset(packet, target, attempts, checksum_precomputed);
  waiting_release_ = false;
  release_due_ = false;
  has_release_ = packet[12] != 0;
  release_sent_ = !has_release_;
  memcpy(release_packet_, ACKNOWLEDGEMENT, sizeof(release_packet_));
  release_packet_[12] = packet[12];
  release_checksum_precomputed_ = packet[12] == 0;
}

void NavienTokenCmd::replace_packet(const uint8_t *packet, uint8_t target, uint8_t attempts,
                                    bool checksum_precomputed) {
  const uint8_t current_target = waiting_release_ ? pending_target_ : target_;
  const bool current_tokened = waiting_release_ ? pending_packet_[12] != 0 : has_release_;
  if (current_target == target && current_tokened == (packet[12] != 0)) return;
  memcpy(pending_packet_, packet, sizeof(pending_packet_));
  pending_target_ = target;
  pending_attempts_ = attempts;
  pending_checksum_precomputed_ = checksum_precomputed;
  waiting_release_ = true;
  sent_ = false;
}

uint8_t *NavienTokenCmd::get_packet(uint8_t &len, uint8_t sys_type) {
  if (!waiting_release_ && sent_count_ >= attempts_ && release_sent_) {
    len = 0;
    return nullptr;
  }
  len = sizeof(packet_);
  if (waiting_release_) {
    memcpy(handoff_packet_, release_packet_, sizeof(handoff_packet_));
    const bool handoff_checksum_precomputed =
      release_checksum_precomputed_ && sys_type == SYS_TYPE_NPE;
    handoff_packet_[offsetof(HEADER, sys_type)] = sys_type;
    uint8_t packet[sizeof(pending_packet_)];
    memcpy(packet, pending_packet_, sizeof(packet));
    uint8_t target = pending_target_;
    uint8_t attempts = pending_attempts_;
    reset(packet, target, attempts, pending_checksum_precomputed_);
    waiting_release_ = false;
    release_due_ = false;
    has_release_ = packet[12] != 0;
    release_sent_ = !has_release_;
    memcpy(release_packet_, ACKNOWLEDGEMENT, sizeof(release_packet_));
    release_packet_[12] = packet[12];
    release_checksum_precomputed_ = packet[12] == 0;
    packet_checksum_precomputed_ = handoff_checksum_precomputed;
    return handoff_packet_;
  }
  if (has_release_ && !release_sent_ && (release_due_ || sent_count_ >= attempts_)) {
    release_sent_ = true;
    packet_checksum_precomputed_ = release_checksum_precomputed_ && sys_type == SYS_TYPE_NPE;
    release_packet_[offsetof(HEADER, sys_type)] = sys_type;
    return release_packet_;
  }
  return NavienCmdBase::get_packet(len, sys_type);
}

bool NavienTokenCmd::is_complete() {
  if (!sent_ || waiting_release_) {
    NavienCmdBase::is_complete();
    return false;
  }

  const bool complete = target_reached();
  NavienCmdBase::is_complete();
  if (!release_sent_ && (complete || timed_out()))
    release_due_ = true;

  return release_sent_ && (complete || timed_out());
}

bool NavienTokenCmd::timed_out() const {
  return sent_ && !waiting_release_ &&
      ((sent_count_ >= attempts_ && report_count_ >= 3) ||
       state_->packet_revision - first_sent_packet_ >= 900);
}

static uint8_t command_token(bool tokened, uint32_t now) {
  if (!tokened) return 0;
  uint8_t token = (now / 39000UL) & 0xFF;
  return token ? token : 0x5A;
}

NavienCmdPower::NavienCmdPower(NAVIEN_STATE *state) : NavienTokenCmd(state) {
}

void NavienCmdPower::send(bool on, bool tokened, uint32_t now) {
  uint8_t packet[sizeof(ACKNOWLEDGEMENT)];
  memcpy(packet, on ? TURN_ON_CMD : TURN_OFF_CMD, sizeof(packet));
  packet[12] = command_token(tokened, now);
  send_packet(packet, on, tokened ? 5 : 2, !tokened);
}

NavienCmdTemperature::NavienCmdTemperature(NAVIEN_STATE *state) : NavienTokenCmd(state) {
}

bool NavienCmdTemperature::send(float temperature, bool space_heating, bool tokened, uint32_t now) {
  if (!(temperature >= 1.0f && temperature <= 100.0f)) return false;
  tokened = tokened && !space_heating;
  uint8_t target = temperature * 2 + 0.5f;
  uint8_t packet[sizeof(ACKNOWLEDGEMENT)];
  memcpy(packet, DHW_SET_TEMP_CMD_TEMPLATE, sizeof(packet));
  packet[12] = command_token(tokened, now);
  packet[space_heating ? 10 : 9] = target;
  space_heating_ = space_heating;
  send_packet(packet, target, tokened ? 5 : 2, false);
  return true;
}

NavienCmdRecirculation::NavienCmdRecirculation(NAVIEN_STATE *state) : NavienTokenCmd(state) {
}

void NavienCmdRecirculation::send(bool on, bool tokened, uint32_t now) {
  uint8_t packet[sizeof(ACKNOWLEDGEMENT)];
  memcpy(packet, on ? SCHEDULED_RECIRC_ON_CMD : SCHEDULED_RECIRC_OFF_CMD, sizeof(packet));
  packet[12] = command_token(tokened, now);
  send_packet(packet, on, tokened ? 3 : 2, !tokened);
}

NavienCmdSendOnly::NavienCmdSendOnly(NAVIEN_STATE *state) : NavienCmdBase(state) {
}

void NavienCmdSendOnly::send(const uint8_t *packet, uint8_t target, uint8_t attempts) {
  reset(packet, target, attempts);
}

bool NavienCmdPresence::send(NavienBusI &bus, uint8_t sys_type) {
  if (sys_type == SYS_TYPE_NHB_H) {
    // NHB-H uses system type 0x04, so its precomputed presence frame has a different checksum.
    // https://github.com/htumanyan/navien/pull/91
    bus.send_raw(NAVILINK_PRESENT_NHB_H, sizeof(NAVILINK_PRESENT_NHB_H));
  } else {
    // Use the standard NaviLink presence frame (0x05) for all other system types.
    bus.send_raw(NAVILINK_PRESENT, sizeof(NAVILINK_PRESENT));
  }
  return true;
}

}  // namespace navien
}  // namespace esphome

#pragma once

#include "navien_proto.h"

namespace esphome {
namespace navien {

struct NAVIEN_STATE;
class NavienBusI;

class NavienCmdI {
 public:
  /**
   * Produce this command's next transmission. The command chooses whether to
   * use the bus's checksum-generating or raw-send path. Return true when this
   * slot was handled; return false when there is currently no packet to send.
   */
  virtual bool send(NavienBusI &bus, uint8_t sys_type) = 0;

  /** Return true when this command has completed and may leave the Link queue. */
  virtual bool is_complete() = 0;
};

class NavienCmdBase : public NavienCmdI {
 public:
  explicit NavienCmdBase(NAVIEN_STATE *state);
  bool send(NavienBusI &bus, uint8_t sys_type) override;
  bool is_complete() override;

 protected:
  virtual uint8_t *get_packet(uint8_t &len, uint8_t sys_type);
  void reset(const uint8_t *packet, uint8_t target, uint8_t attempts, bool checksum_precomputed = false);
  virtual bool target_reached() const = 0;
  virtual bool timed_out() const;
  bool fresh_water() const;
  bool fresh_gas() const;
  virtual bool uses_gas() const { return false; }
  virtual bool report_valid() const;

  NAVIEN_STATE *state_ = nullptr;
  uint8_t packet_[sizeof(ACKNOWLEDGEMENT)] = {};
  uint8_t target_ = 0;
  uint8_t attempts_ = 0;
  uint8_t sent_count_ = 0;
  uint32_t water_at_send_ = 0;
  uint32_t gas_at_send_ = 0;
  bool sent_ = false;
  uint32_t observed_water_ = 0;
  uint32_t observed_gas_ = 0;
  uint32_t first_sent_packet_ = 0;
  uint32_t report_count_ = 0;
  bool checksum_precomputed_ = false;
  bool packet_checksum_precomputed_ = false;
};

class NavienTokenCmd : public NavienCmdBase {
 public:
  explicit NavienTokenCmd(NAVIEN_STATE *state);
  bool is_complete() override;

 protected:
  uint8_t *get_packet(uint8_t &len, uint8_t sys_type) override;
  void send_packet(const uint8_t *packet, uint8_t target, uint8_t attempts, bool checksum_precomputed);
  void replace_packet(const uint8_t *packet, uint8_t target, uint8_t attempts, bool checksum_precomputed);
  bool timed_out() const override;

 private:
  uint8_t release_packet_[sizeof(ACKNOWLEDGEMENT)] = {};
  uint8_t handoff_packet_[sizeof(ACKNOWLEDGEMENT)] = {};
  uint8_t pending_packet_[sizeof(ACKNOWLEDGEMENT)] = {};
  uint8_t pending_target_ = 0;
  uint8_t pending_attempts_ = 0;
  bool waiting_release_ = false;
  bool release_due_ = false;
  bool release_sent_ = false;
  bool has_release_ = false;
  bool release_checksum_precomputed_ = false;
  bool pending_checksum_precomputed_ = false;
};

class NavienCmdPower : public NavienTokenCmd {
 public:
  explicit NavienCmdPower(NAVIEN_STATE *state);
  void send(bool on, bool tokened, uint32_t now);
 protected:
  bool target_reached() const override;
};

class NavienCmdTemperature : public NavienTokenCmd {
 public:
  explicit NavienCmdTemperature(NAVIEN_STATE *state);
  bool send(float temperature, bool space_heating, bool tokened, uint32_t now);
 private:
  bool target_reached() const override;
  bool uses_gas() const override;
  bool report_valid() const override;
  bool space_heating_ = false;
};

class NavienCmdRecirculation : public NavienTokenCmd {
 public:
  explicit NavienCmdRecirculation(NAVIEN_STATE *state);
  void send(bool on, bool tokened, uint32_t now);
 protected:
  bool target_reached() const override;
};

class NavienCmdSendOnly : public NavienCmdBase {
 public:
  explicit NavienCmdSendOnly(NAVIEN_STATE *state);
  void send(const uint8_t *packet, uint8_t target, uint8_t attempts);
 protected:
  bool target_reached() const override { return sent_count_ >= attempts_; }
};

class NavienCmdEvent : public NavienCmdI {
 public:
  explicit NavienCmdEvent(NAVIEN_STATE *state);
  bool send(NavienBusI &bus, uint8_t sys_type) override;
  bool is_complete() override;
  void send();

 private:
  uint8_t *get_packet(uint8_t &len, uint8_t sys_type);
  const NAVIEN_STATE *state_ = nullptr;
  uint8_t sent_count_ = 0;
  uint32_t first_sent_packet_ = 0;
  uint32_t water_at_send_ = 0;
  bool release_due_ = false;
  bool release_sent_ = false;
  uint8_t packet_[sizeof(ACKNOWLEDGEMENT)] = {};
  bool packet_checksum_precomputed_ = false;
};

class NavienCmdPresence : public NavienCmdI {
 public:
  /** Send one NaviLink-present frame, using the raw path when its template applies. */
  bool send(NavienBusI &bus, uint8_t sys_type) override;
  bool is_complete() override { return false; }

 private:
  uint8_t packet_[sizeof(NAVILINK_PRESENT)] = {};
};

}  // namespace navien
}  // namespace esphome
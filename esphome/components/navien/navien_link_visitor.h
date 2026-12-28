#pragma once

#include "navien_cmd.h"

namespace esphome {
namespace navien {

class NavienLink;

/**
 * Callback interface (per Gof Visitor pattern) for NavienLink to call
 * when it receives and parses various packets (water, gas, etc).
 */
class NavienLinkVisitorI{
public:
  /**
   * Called when the direction is from Navien to reporting device
   * and type field is PACKET_DST_WATER
   * @param water - the data payload of the water packet
   * @param src - the source address from the packet header
   */
  virtual void on_water(const WATER_DATA & water, uint8_t src) = 0;

  /**
   * Called when the direction is from Navien to reporting device
   * and type field is PACKET_DST_GAS
   * @param gas - the data payload of the gas packet
   * @param src - the source address from the packet header
   */
  virtual void on_gas(const GAS_DATA & gas, uint8_t src)   = 0;
  virtual void on_error()     = 0;
  virtual void set_link(NavienLink *link) { (void) link; }
};

}  // namespace navien
}  // namespace esphome
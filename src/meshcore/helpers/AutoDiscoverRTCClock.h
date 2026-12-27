#pragma once

#include <Mesh.h>

// [LP] Stock MeshCore-compatible external RTC clock. The bus is bit-banged because the
// low-power target does not carry the Arduino Wire implementation.
class AutoDiscoverRTCClock : public mesh::RTCClock {
  mesh::RTCClock* _fallback;
  uint8_t _device = 0;
  bool _write_pending = false;

public:
  explicit AutoDiscoverRTCClock(mesh::RTCClock& fallback) : _fallback(&fallback) { }

  void begin();
  uint32_t getCurrentTime() override;
  void setCurrentTime(uint32_t time) override;
  void tick() override { _fallback->tick(); }
};

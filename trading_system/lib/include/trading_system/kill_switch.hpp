#pragma once

namespace brindco {

// The firm-wide stop. A plain armed flag, checked in the single-writer path before any order
// reaches the gateway (so it is structurally unbypassable). The orchestrator also cancels
// open orders when it is armed; this type just holds the state so every layer reads one truth.
class KillSwitch {
 public:
  void arm() { armed_ = true; }
  void disarm() { armed_ = false; }
  bool armed() const { return armed_; }

 private:
  bool armed_ = false;
};

}  // namespace brindco

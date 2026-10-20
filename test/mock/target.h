#pragma once
// Stand-in for src/repeater/target.h: CommonRadioPrefs.cpp talks to the global radio_driver.
#include <stdint.h>
struct MockRadio { int8_t tx = 0; bool boost = false;
  void setTxPower(int8_t d) { tx = d; } bool setRxBoostedGainMode(bool e) { boost = e; return true; } };
extern MockRadio radio_driver;

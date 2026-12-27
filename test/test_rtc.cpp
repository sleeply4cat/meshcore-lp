// Exercise the real software I2C driver against register banks on a simulated bus.
#include <helpers/ArduinoHelpers.h>
#include <helpers/AutoDiscoverRTCClock.h>
#include <hal/board.h>
#include <hal/gpio.h>
#include <cassert>
#include <cstdio>
#include <cstring>

static uint32_t elapsed;
extern "C" uint32_t sys_millis() { return elapsed; }
extern "C" void sys_delay_us(uint32_t) {}

enum { DS = 0x68, RV = 0x52, PCF = 0x51, RX = 0x32 };
static bool present[128];
static uint8_t regs[128][256];
static bool sda = true, scl = true, active, reading, sample;
static bool idle_sda, idle_scl;
static uint8_t address, reg, byte, bit, index_in_frame;

static void drive(uint32_t pin, bool high) {
  if (pin == PIN_I2C_SDA) {
    idle_sda = false;
    if (scl && high != sda) { // START, repeated START or STOP
      active = !high;
      index_in_frame = bit = byte = 0;
      reading = false;
    }
    sda = high;
    return;
  }
  assert(pin == PIN_I2C_SCL);
  idle_scl = false;
  bool rising = !scl && high;
  scl = high;
  if (!active || !rising) return;
  if (bit < 8) {
    if (reading) sample = (regs[address][reg] & (0x80 >> bit)) != 0;
    else byte = (byte << 1) | sda;
    ++bit;
    return;
  }
  if (!index_in_frame) {
    address = byte >> 1;
    reading = byte & 1;
  } else if (reading) {
    ++reg;
  } else if (index_in_frame == 1) {
    reg = byte;
  } else {
    regs[address][reg++] = byte;
  }
  sample = !present[address];  // NACK when unplugged
  ++index_in_frame;
  bit = byte = 0;
}

void gpio_input(uint32_t pin, uint32_t pull) { assert(pull == GPIO_PIN_CNF_PULL_Pullup); drive(pin, true); }
void gpio_output(uint32_t pin, bool high) { assert(!high); drive(pin, false); }
void gpio_disconnect(uint32_t pin) { (pin == PIN_I2C_SDA ? idle_sda : idle_scl) = true; }
bool gpio_read(uint32_t pin) { assert(pin == PIN_I2C_SDA && scl && sda); return sample; }

int main() {
  VolatileRTCClock fallback;
  AutoDiscoverRTCClock rtc(fallback);
  rtc.begin();
  assert(idle_sda && idle_scl && !active);
  assert(rtc.getCurrentTime() == 1715770351);
  const uint32_t noon = 1798372800; // Sunday 2026-12-27 UTC
  rtc.setCurrentTime(noon);
  elapsed += 2500;
  rtc.tick();
  assert(rtc.getCurrentTime() == noon + 2);

  for (int dev : {DS, RV, PCF, RX}) {
    present[dev] = true;
    regs[RV][0x10] = 0x82;
    regs[DS][0x0f] = 0x88;
    rtc.begin();
    if (dev == RV) assert(regs[RV][0x37] == 0xb4 && regs[RV][0x10] == 0x80);
    rtc.setCurrentTime(noon);
    auto r = &regs[dev][dev == RX ? 0x10 : dev == PCF ? 2 : 0];
    assert(r[0] == 0 && r[1] == 0 && r[2] == 0x12 && r[5] == 0x12 && r[6] == 0x26);
    assert(r[dev == PCF ? 3 : 4] == 0x27);
    if (dev == DS) assert(r[3] == 7 && regs[DS][0x0f] == 8);
    if (dev == RX) assert(regs[RX][0x1e] == 0);
    r[0] = 0x15;
    assert(rtc.getCurrentTime() == noon + 15);
    present[dev] = false;
    elapsed += 3000;
    assert(rtc.getCurrentTime() == noon + 18);  // read failure
    rtc.setCurrentTime(noon + 30);
    elapsed += 2000;
    assert(rtc.getCurrentTime() == noon + 32);
    present[dev] = true;
    assert(rtc.getCurrentTime() == noon + 32 && r[0] == 0x32);
    fallback.setCurrentTime(0);
    assert(rtc.getCurrentTime() == noon + 32);
    present[dev] = false;
    rtc.setCurrentTime(noon + 35);
    rtc.setCurrentTime(noon - 20);  // latest correction wins, including a backwards step
    elapsed += 3000;
    present[dev] = true;
    assert(rtc.getCurrentTime() == noon - 17 && r[0] == 0x43);
    fallback.setCurrentTime(0);
    assert(rtc.getCurrentTime() == noon - 17);
    rtc.setCurrentTime(noon - 45);  // intentional backwards correction
    assert(r[1] == 0x59 && r[2] == 0x11 && rtc.getCurrentTime() == noon - 45);
    present[dev] = false;
    assert(rtc.getCurrentTime() == noon - 45);
    assert(idle_sda && idle_scl && !active);
  }

  present[DS] = present[PCF] = true;
  rtc.begin();
  rtc.setCurrentTime(noon);
  assert(regs[PCF][4] == 0x11); // DS takes precedence
  auto r = regs[DS];
  r[2] = 0x61; // 1 PM
  assert(rtc.getCurrentTime() == noon + 3600);
  r[2] = 0x52; // 12 AM
  assert(rtc.getCurrentTime() == noon - 43200);
  r[2] = 0x72; // 12 PM
  assert(rtc.getCurrentTime() == noon);
  r[0] = 0x1a;
  assert(rtc.getCurrentTime() == noon); // invalid BCD
  r[0] = 0;
  r[4] = 0x31; r[5] = 2;
  assert(rtc.getCurrentTime() == noon); // invalid calendar date
  for (uint32_t t : {946684800u, 951782400u, 1709164800u, 4107542400u, UINT32_MAX}) {
    rtc.setCurrentTime(t);
    fallback.setCurrentTime(0);
    assert(rtc.getCurrentTime() == t);
  }
  puts("RTC tests passed (software clock, DS3231, RV3028, PCF8563, RX8130CE)");
}

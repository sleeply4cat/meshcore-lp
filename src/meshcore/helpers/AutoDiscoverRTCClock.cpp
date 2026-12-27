#include "AutoDiscoverRTCClock.h"
#include <stddef.h>
#include "hal/board.h"
#include "hal/gpio.h"
#include "hal/system.h"
#include <RTClib.h>

namespace {

enum : uint8_t { DS3231 = 0x68, RV3028 = 0x52, PCF8563 = 0x51, RX8130CE = 0x32 };

// The J5 header normally gets pull-ups from the attached OLED/RTC module. Use the
// nRF52 pull-up during transactions as well so a bare RTC module can be probed.
static void release_line(uint32_t pin) { gpio_input(pin, GPIO_PIN_CNF_PULL_Pullup); }
static void pull_low(uint32_t pin) { gpio_output(pin, false); }
static void i2c_delay() { sys_delay_us(5); }

static void start() {
  release_line(PIN_I2C_SDA); i2c_delay(); release_line(PIN_I2C_SCL); i2c_delay();
  pull_low(PIN_I2C_SDA); i2c_delay(); pull_low(PIN_I2C_SCL);
}

static void stop() {
  pull_low(PIN_I2C_SDA); i2c_delay(); release_line(PIN_I2C_SCL); i2c_delay();
  release_line(PIN_I2C_SDA); i2c_delay();
  gpio_disconnect(PIN_I2C_SDA);
  gpio_disconnect(PIN_I2C_SCL);
}

static void write_bit(bool bit) {
  if (bit) release_line(PIN_I2C_SDA); else pull_low(PIN_I2C_SDA);
  i2c_delay(); release_line(PIN_I2C_SCL); i2c_delay();
  pull_low(PIN_I2C_SCL);
}

static bool write_byte(uint8_t value) {
  for (uint8_t mask = 0x80; mask; mask >>= 1) write_bit((value & mask) != 0);
  release_line(PIN_I2C_SDA); i2c_delay(); release_line(PIN_I2C_SCL); i2c_delay();
  bool ack = !gpio_read(PIN_I2C_SDA); pull_low(PIN_I2C_SCL); return ack;
}

static uint8_t read_byte(bool ack) {
  uint8_t value = 0;
  release_line(PIN_I2C_SDA); i2c_delay();
  for (uint8_t mask = 0x80; mask; mask >>= 1) {
    release_line(PIN_I2C_SCL); i2c_delay();
    if (gpio_read(PIN_I2C_SDA)) value |= mask;
    pull_low(PIN_I2C_SCL); i2c_delay();
  }
  write_bit(!ack);
  return value;
}

static bool write_reg(uint8_t address, uint8_t reg, const uint8_t* data, size_t len) {
  start(); bool ok = write_byte(address << 1) && write_byte(reg);
  for (size_t i = 0; ok && i < len; ++i) ok = write_byte(data[i]);
  stop(); return ok;
}

static bool read_reg(uint8_t address, uint8_t reg, uint8_t* data, size_t len) {
  start(); bool ok = write_byte(address << 1) && write_byte(reg);
  if (ok) { start(); ok = write_byte((address << 1) | 1); }
  for (size_t i = 0; ok && i < len; ++i) data[i] = read_byte(i + 1 < len);
  stop(); return ok;
}

static uint8_t bcd(uint8_t x) { return (uint8_t)((x / 10u) << 4 | (x % 10u)); }
static uint8_t bin(uint8_t x) {
  if ((x & 15u) > 9 || (x >> 4) > 9) return 0xff;
  return (x >> 4) * 10u + (x & 15u);
}

static uint8_t weekday(const DateTime& dt) {
  // Sunday = 0, remapped below for the DS3231.
  uint32_t days = dt.unixtime() / 86400u;
  return (uint8_t)((days + 4u) % 7u);
}

static bool decode(const uint8_t* r, uint8_t device, uint32_t& out) {
  uint8_t sec = bin(r[0] & 0x7f), min = bin(r[1] & 0x7f), hour = bin(r[2] & 0x3f);
  if (device == DS3231 && (r[2] & 0x40)) {
    hour = bin(r[2] & 0x1f);
    if (hour < 1 || hour > 12) return false;
    hour = hour % 12 + ((r[2] & 0x20) ? 12 : 0);
  }
  uint8_t day = bin(r[device == PCF8563 ? 3 : 4] & 0x3f);
  uint8_t month = bin(r[5] & 0x1f);
  uint8_t yy = bin(r[6]);
  if (sec > 59 || min > 59 || hour > 23 || day < 1 || month < 1 || month > 12 || yy > 99) return false;

  // RTClib uses years 2000..2099 for the PCF8563 regardless of the century flag.
  uint16_t year = 2000 + yy;
  if (device == DS3231 && (r[5] & 0x80)) year += 100;
  static const uint8_t mdays[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  bool leap = year % 4 == 0 && year != 2100;
  if (day > mdays[month - 1] + (month == 2 && leap)) return false;
  // 10957 days from 1970-01-01 to 2000-01-01. The epoch fits through early 2106.
  uint32_t days = 10957 + (year - 2000) * 365 + (year - 1997) / 4 - (year > 2100);
  for (uint8_t m = 1; m < month; ++m) days += mdays[m - 1] + (m == 2 && leap);
  uint64_t seconds = (days + day - 1) * 86400ull + hour * 3600u + min * 60u + sec;
  if (seconds > UINT32_MAX) return false;
  out = (uint32_t)seconds;
  return true;
}

static uint8_t time_register(uint8_t device) {
  return device == RX8130CE ? 0x10 : (device == PCF8563 ? 0x02 : 0x00);
}

static bool read_time(uint8_t device, uint32_t& out) {
  uint8_t r[7];
  return read_reg(device, time_register(device), r, sizeof(r)) && decode(r, device, out);
}

static bool set_time(uint8_t device, uint32_t value) {
  DateTime dt(value);
  if (dt.year() < 2000 || (device != DS3231 && dt.year() >= 2100)) return false;
  uint8_t dow = weekday(dt);
  if (device == DS3231 && dow == 0) dow = 7;
  uint8_t r[] = {bcd(dt.second()), bcd(dt.minute()), bcd(dt.hour()), dow,
                 bcd(dt.day()), bcd(dt.month()), bcd(dt.year() % 100)};
  if (device == DS3231 && dt.year() >= 2100) r[5] |= 0x80;
  if (device == PCF8563) {
    r[3] = bcd(dt.day());
    r[4] = dow;
  }
  if (device == RX8130CE) {
    const uint8_t stop = 0x40, run = 0;
    if (!write_reg(device, 0x1e, &stop, 1)) return false;
    bool ok = write_reg(device, time_register(device), r, sizeof(r));
    return write_reg(device, 0x1e, &run, 1) && ok;
  }
  if (!write_reg(device, time_register(device), r, sizeof(r))) return false;
  if (device == DS3231) {
    uint8_t status;
    if (!read_reg(device, 0x0f, &status, 1)) return false;
    status &= ~0x80;  // clear OSF after setting the time, like RTClib
    return write_reg(device, 0x0f, &status, 1);
  }
  return true;
}

static bool probe(uint8_t address) {
  start(); bool ok = write_byte(address << 1); stop(); return ok;
}

static void init_device(uint8_t device) {
  if (device == RV3028) {
    const uint8_t zero = 0x00, dsm = 0xB4;
    write_reg(device, 0x35, &zero, 1); // disable CLKOUT
    write_reg(device, 0x37, &dsm, 1);  // stock DSM + trickle charger (TCE)
    uint8_t control;
    if (read_reg(device, 0x10, &control, 1) && (control & 0x02)) {
      control &= ~0x02;  // set24HourMode(), keeping the other Control 2 bits
      write_reg(device, 0x10, &control, 1);
    }
  } else if (device == RX8130CE) {
    const uint8_t zero = 0x00;
    write_reg(device, 0x30, &zero, 1); // digital offset
    write_reg(device, 0x1c, &zero, 1); // extension
    write_reg(device, 0x1d, &zero, 1); // flags
    write_reg(device, 0x1e, &zero, 1); // control 0, clear STOP
    write_reg(device, 0x1f, &zero, 1); // control 1
    write_reg(device, 0x28, &zero, 1); // real-time clock mode
    write_reg(device, 0x26, &zero, 1); // battery switch enabled
  }
}

} // namespace

void AutoDiscoverRTCClock::begin() {
  gpio_disconnect(PIN_I2C_SDA);
  gpio_disconnect(PIN_I2C_SCL);
  _device = 0;
  _write_pending = false;
  const uint8_t devices[] = {
#ifndef DISABLE_DS3231_PROBE
    DS3231,
#endif
    RV3028, PCF8563, RX8130CE
  };
  for (uint8_t device : devices) {
    if (!probe(device)) continue;
    init_device(device);
    if (!_device) _device = device;  // same priority as the stock repeater
  }
}

uint32_t AutoDiscoverRTCClock::getCurrentTime() {
  // A stale chip must not undo a correction made during an I2C outage.
  // Retry on time queries only, with the elapsed time included.
  if (_write_pending) {
    _fallback->tick();
    uint32_t now = _fallback->getCurrentTime();
    _write_pending = !set_time(_device, now);
    return now;
  }
  uint32_t value;
  if (_device && read_time(_device, value)) {
    _fallback->setCurrentTime(value);
    return value;
  }
  _fallback->tick();
  return _fallback->getCurrentTime();
}

void AutoDiscoverRTCClock::setCurrentTime(uint32_t time) {
  // Mirror every correction, including intentional backwards steps from lp.timesrc.
  _fallback->setCurrentTime(time);
  _write_pending = _device && !set_time(_device, time);
}

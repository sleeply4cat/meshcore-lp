// Host stand-ins for the HAL functions arduino_compat.cpp links against.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
extern "C" {
bool usb_connected(void) { return false; }
int usb_read(uint8_t*, int) { return 0; }
int usb_write(const uint8_t*, int n) { return n; }
void usb_flush(void) {}
void rng_fill(void* p, size_t n) { memset(p, 0x5a, n); }
}

#pragma once
#include <stddef.h>

// [LP] Keep the overflow flag across USB reads. A truncated command can still
// be valid (e.g. a shorter blacklist prefix), so reject the entire line.
class SerialCommand {
  char buffer[160] = {};
  size_t length = 0;
  bool overflow = false;

public:
  enum Result { Ignore, Echo, Erase, Ready, TooLong };
  char* data() { return buffer; }
  void reset() {
    length = 0;
    buffer[0] = 0;
    overflow = false;
  }

  Result feed(int c) {
    if (c == '\r') return overflow ? TooLong : (length ? Ready : Ignore);
    if (overflow) return Ignore;
    if (c == 8 || c == 127) {
      if (!length) return Ignore;
      buffer[--length] = 0;
      return Erase;
    }
    if (c < 32) return Ignore;
    if (length == sizeof(buffer) - 1) {
      overflow = true;
      return Ignore;
    }
    buffer[length++] = (char)c;
    buffer[length] = 0;
    return Echo;
  }
};

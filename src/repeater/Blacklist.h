#pragma once
#include <Adafruit_LittleFS.h>
#include <Packet.h>

// [LP] Manual path and channel filters for received floods only.
class Blacklist {
  struct Path { uint8_t size, bytes[4]; };
  struct Rules {
    uint8_t version = 1, paths = 0, channels = 0;
    Path path[30] = {};
    char chan[15][32] = {};
  } rules;
  // The on-flash layout contains bytes only. Never serialize keys or counters.
  static_assert(sizeof(Rules) == 633, "bump the blacklist file version when changing layout");
  struct Channel { uint8_t hash, key[CIPHER_KEY_SIZE]; };
  Channel cache[15] = {};
  bool load_failed = false;
  uint32_t path_hits = 0, chan_hits = 0;

  static bool validChannel(const char* text);
  static bool parsePath(const char* text, Path& path);
  static bool edit(Rules& next, bool paths, const char* value, bool add);
  void list(bool paths, unsigned offset, char* reply) const;
  void apply(const Rules& next);

public:
  bool load(Adafruit_LittleFS& fs);
  bool command(Adafruit_LittleFS& fs, char* command, char* reply);
  bool reject(const mesh::Packet& pkt);
};

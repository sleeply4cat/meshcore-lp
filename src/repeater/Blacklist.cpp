#include "Blacklist.h"
#include <Utils.h>
#include <helpers/UTF8Helpers.h>
#include <cstdio>
#include <cstring>

static constexpr char filename[] = "/lp_blacklist";
static constexpr size_t reply_size = 150;  // leave space for a reflected CLI prefix

bool Blacklist::parsePath(const char* value, Path& path) {
  size_t n = strlen(value);
  if (!n || n % 2 || n > 2 * sizeof(path.bytes)) return false;
  for (size_t i = 0; i < n; ++i) if (!mesh::Utils::isHexChar(value[i])) return false;
  path.size = n / 2;
  return mesh::Utils::fromHex(path.bytes, path.size, value);
}

bool Blacklist::validChannel(const char* value) {
  if (*value != '#')
    return strlen(value) == 2 && mesh::Utils::isHexChar(value[0]) && mesh::Utils::isHexChar(value[1]);
  size_t n = strlen(value);
  if (n < 2 || n >= sizeof(Rules::chan[0]) || mesh::validUtf8PrefixLength(value, n) != n) return false;
  for (size_t i = 1; i < n; ++i)
    if ((uint8_t)value[i] <= ' ' || value[i] == ',' || value[i] == 127) return false;
  return true;
}

void Blacklist::apply(const Rules& next) {
  rules = next;
  for (unsigned i = 0; i < rules.channels; ++i) {
    const char* name = rules.chan[i];
    if (*name == '#') {
      mesh::Utils::sha256(cache[i].key, CIPHER_KEY_SIZE, (const uint8_t*)name, strlen(name));
      mesh::Utils::sha256(&cache[i].hash, 1, cache[i].key, CIPHER_KEY_SIZE);
    } else {
      mesh::Utils::fromHex(&cache[i].hash, 1, name);
    }
  }
}

bool Blacklist::load(Adafruit_LittleFS& fs) {
  auto f = fs.open(filename);
  load_failed = false;
  if (!f) {
    apply(Rules{});
    return true;
  }
  load_failed = true;  // retain unrecognized data until compatible firmware is restored
  Rules next;
  bool ok = f.size() == sizeof(next) && f.read(&next, sizeof(next)) == sizeof(next);
  f.close();
  if (!ok || next.version != 1 || next.paths > 30 || next.channels > 15) return false;
  for (unsigned i = 0; i < next.paths; ++i)
    if (!next.path[i].size || next.path[i].size > 4) return false;
  for (unsigned i = 0; i < next.channels; ++i)
    if (!memchr(next.chan[i], 0, sizeof(next.chan[i])) || !validChannel(next.chan[i])) return false;
  apply(next);
  load_failed = false;
  // Preview builds persisted empty lists. Reclaim the slot once on upgrade.
  if (!next.paths && !next.channels) fs.removeAtomic(filename);
  return true;
}

bool Blacklist::reject(const mesh::Packet& pkt) {
  if (!pkt.isRouteFlood() || (!rules.paths && !rules.channels)) return false;
  if (!mesh::Packet::isValidPathLen(pkt.path_len) || pkt.payload_len > sizeof(pkt.payload)) return false;
  const uint8_t width = pkt.getPathHashSize();
  for (unsigned hop = 0; hop < pkt.getPathHashCount(); ++hop) {
    for (unsigned i = 0; i < rules.paths; ++i) {
      const auto& p = rules.path[i];
      // Same prefix semantics as the SPb/OverkillFPV API, including short wire hashes.
      if (!memcmp(pkt.path + hop * width, p.bytes, p.size < width ? p.size : width)) {
        ++path_hits;
        return true;
      }
    }
  }
  if (pkt.getPayloadType() != PAYLOAD_TYPE_GRP_TXT && pkt.getPayloadType() != PAYLOAD_TYPE_GRP_DATA) return false;
  if (pkt.payload_len < 1 + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE) return false;
  for (unsigned i = 0; i < rules.channels; ++i) {
    if (cache[i].hash != pkt.payload[0]) continue;
    if (rules.chan[i][0] == '#') {
      uint8_t key[PUB_KEY_SIZE] = {}, scratch[MAX_PACKET_PAYLOAD];
      memcpy(key, cache[i].key, CIPHER_KEY_SIZE);
      if (!mesh::Utils::MACThenDecrypt(key, scratch, pkt.payload + 1, pkt.payload_len - 1)) continue;
    }
    ++chan_hits;
    return true;
  }
  return false;
}

bool Blacklist::edit(Rules& next, bool paths, const char* value, bool add) {
  Path path{};
  char channel[32] = {};
  if (paths) {
    if (!parsePath(value, path)) return false;
  } else {
    if (!validChannel(value)) return false;
    if (*value == '#') strcpy(channel, value);
    else {
      uint8_t hash;
      mesh::Utils::fromHex(&hash, 1, value);
      mesh::Utils::toHex(channel, &hash, 1);
    }
  }
  auto& count = paths ? next.paths : next.channels;
  unsigned i = 0;
  while (i < count && (paths ? memcmp(&next.path[i], &path, sizeof(path)) : strcmp(next.chan[i], channel))) ++i;
  if (add) {
    if (i < count) return true;
    if (count == (paths ? 30 : 15)) return false;
    if (paths) next.path[count] = path;
    else strcpy(next.chan[count], channel);
    ++count;
  } else if (i < count) {
    --count;
    if (paths) {
      memmove(next.path + i, next.path + i + 1, (count - i) * sizeof(path));
      next.path[count] = {};
    } else {
      memmove(next.chan + i, next.chan + i + 1, (count - i) * sizeof(channel));
      memset(next.chan[count], 0, sizeof(channel));
    }
  }
  return true;
}

void Blacklist::list(bool paths, unsigned offset, char* reply) const {
  const unsigned count = paths ? rules.paths : rules.channels;
  if (offset >= count) { strcpy(reply, "-none-"); return; }
  size_t used = 0;
  for (unsigned i = offset; i < count; ++i) {
    char hex[9];
    if (paths) mesh::Utils::toHex(hex, rules.path[i].bytes, rules.path[i].size);
    const char* item = paths ? hex : rules.chan[i];
    if (used + strlen(item) + 16 >= reply_size) {
      snprintf(reply + used, reply_size - used, "... next:%u", i);
      return;
    }
    used += snprintf(reply + used, reply_size - used, "%s%s", used ? "," : "", item);
  }
}

bool Blacklist::command(Adafruit_LittleFS& fs, char* cmd, char* reply) {
  if (strncmp(cmd, "blacklist ", 10)) return false;
  if (load_failed) {
    strcpy(reply, "Err - invalid or unsupported blacklist file, edits disabled");
    return true;
  }
  cmd += 10;
  if (!strcmp(cmd, "stats")) {
    snprintf(reply, reply_size, "path=%lu chan=%lu", (unsigned long)path_hits, (unsigned long)chan_hits);
    return true;
  }
  strcpy(reply, "Err - bad blacklist command");
  bool paths = !strncmp(cmd, "path ", 5);
  if (!paths && strncmp(cmd, "chan ", 5)) return true;
  cmd += 5;
  if (!strcmp(cmd, "list") || !strncmp(cmd, "list ", 5)) {
    unsigned offset = 0;
    if (cmd[4]) {
      if (!cmd[5]) return true;
      for (const char* p = cmd + 5; *p; ++p) {
        if (*p < '0' || *p > '9' || offset > 30) return true;
        offset = offset * 10 + *p - '0';
      }
    }
    list(paths, offset, reply);
    return true;
  }
  Rules next = rules;
  if (!strcmp(cmd, "clear")) {
    if (paths) { next.paths = 0; memset(next.path, 0, sizeof(next.path)); }
    else { next.channels = 0; memset(next.chan, 0, sizeof(next.chan)); }
  } else {
    bool add = !strncmp(cmd, "add ", 4);
    if (!add && strncmp(cmd, "rem ", 4)) return true;
    char* item = cmd + 4;
    while (item) {
      char* comma = strchr(item, ',');
      if (comma) *comma = 0;
      if (!edit(next, paths, item, add)) {
        strcpy(reply, "Err - invalid entry or list full");
        return true;
      }
      item = comma ? comma + 1 : nullptr;
    }
  }
  if (memcmp(&next, &rules, sizeof(next))) {
    bool saved = next.paths || next.channels
        ? fs.replaceFile(filename, (const uint8_t*)&next, sizeof(next))
        : fs.removeAtomic(filename);
    if (!saved) {
      strcpy(reply, "Err - blacklist save failed");
      return true;
    }
    apply(next);
  }
  strcpy(reply, "OK");
  return true;
}

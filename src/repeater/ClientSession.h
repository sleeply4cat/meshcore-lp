#pragma once

#include <helpers/ClientACL.h>
#include <helpers/sensors/LPPDataHelpers.h>

// [LP] Keep the repeater's 1.19 login and subscription rules testable without a radio.
namespace ClientSession {

inline ClientInfo* login(ClientACL& acl, const mesh::Identity& sender, const uint8_t* secret,
                         uint32_t timestamp, const char* password, const char* admin,
                         const char* read_only, const char* guest, bool& save) {
  save = false;
  if (!*password) {
    ClientInfo* known = acl.getClient(sender.pub_key, PUB_KEY_SIZE);
    if (known) return known;
  }
  uint8_t role;
  if (!strcmp(password, admin)) role = PERM_ACL_ADMIN;
  else if (*read_only && !strcmp(password, read_only)) role = PERM_ACL_READ_ONLY;
  else if (!strcmp(password, guest)) role = PERM_ACL_GUEST;
  else return nullptr;

  bool shared = role != PERM_ACL_ADMIN;
  ClientInfo* c = acl.putClient(sender, 0, shared);
  if (!c || timestamp <= c->last_timestamp) return nullptr;
  c->last_timestamp = timestamp;
  if (!shared || !c->permissions || c->shared_login) {
    c->permissions = (c->permissions & ~PERM_ACL_ROLE_MASK) | role;
    c->shared_login = shared;
  }
  memcpy(c->shared_secret, secret, PUB_KEY_SIZE);
  save = !shared;
  return c;
}

inline bool canSubscribe(const ClientInfo& c) {
  return (c.permissions & PERM_ACL_ROLE_MASK) >= PERM_ACL_READ_ONLY;
}

inline bool subscribed(const ClientInfo& c, uint32_t now) {
  const auto& s = c.extra.sensor;
  return canSubscribe(c) && s.scope_region_id && s.min_deltas_len && now <= s.expiry_timestamp;
}

inline void unsubscribe(ClientInfo& c) {
  memset(&c.extra.sensor, 0, sizeof(c.extra.sensor));
}

// Validate the entire request before replacing a live subscription.
inline bool subscribe(ClientInfo& c, const uint8_t* data, size_t len, uint16_t scope,
                      uint32_t now, uint16_t limit, uint16_t& timeout) {
  auto& s = c.extra.sensor;
  if (!canSubscribe(c) || !scope || len < 8) return false;
  size_t count = data[7];
  if (!count || count > sizeof(s.min_deltas) || count > len - 8) return false;
  const uint8_t* deltas = data + 8;
  for (size_t i = 0; i < count;) {
    if (count - i < 3) return false;
    uint8_t type = deltas[i + 1];
    size_t size = LPPData::getDataSize(type);
    if (size > sizeof(uint32_t) || size + 2 > count - i) return false;
    if (LPPData::isSigned(type) && (deltas[i + 2] & 0x80)) return false;
    i += size + 2;
  }
  memcpy(&timeout, data + 4, 2);
  if (timeout > limit) timeout = limit;
  memcpy(&s.push_tag, data, 4);
  s.scope_region_id = scope;
  s.expiry_timestamp = now + timeout;
  if (s.min_deltas_len != count || memcmp(s.min_deltas, deltas, count))
    memset(s.prev_telem, 0, sizeof(s.prev_telem));
  s.min_deltas_len = count;
  memcpy(s.min_deltas, deltas, count);
  return true;
}

// LPP scalars are big-endian. Widen before subtracting so even full-range
// unsigned 32-bit readings and signed zero crossings have an exact delta.
inline int64_t rawValue(const uint8_t* data, size_t size, bool is_signed) {
  uint32_t value = 0;
  for (size_t i = 0; i < size; ++i) value = (value << 8) | data[i];
  if (is_signed && (data[0] & 0x80)) return int64_t(value) - (int64_t(1) << (8 * size));
  return value;
}

inline bool telemetryChanged(ClientInfo& c, const uint8_t* buf, size_t len) {
  auto& s = c.extra.sensor;
  uint8_t snapshot[sizeof(s.prev_telem)] = {};
  bool changed = false;
  // Keep the subscription's field order and the stock zero for missing readings.
  for (size_t i = 0; i < s.min_deltas_len;) {
    const uint8_t channel = s.min_deltas[i], type = s.min_deltas[i + 1];
    const size_t size = LPPData::getDataSize(type);
    snapshot[i] = channel;
    snapshot[i + 1] = type;
    for (size_t j = 0; j + 2 <= len;) {
      const size_t n = LPPData::getDataSize(buf[j + 1]);
      if (j + 2 + n > len) return false;
      if (buf[j] == channel && buf[j + 1] == type) {
        memcpy(snapshot + i + 2, buf + j + 2, size);
        break;
      }
      j += 2 + n;
    }
    const bool sign = LPPData::isSigned(type);
    const int64_t delta = rawValue(snapshot + i + 2, size, sign) - rawValue(s.prev_telem + i + 2, size, sign);
    const int64_t threshold = rawValue(s.min_deltas + i + 2, size, false);
    if (delta > threshold || delta < -threshold) changed = true;
    i += 2 + size;
  }
  // Changes below the threshold accumulate relative to the last reported sample.
  if (changed) memcpy(s.prev_telem, snapshot, s.min_deltas_len);
  return changed;
}

} // namespace ClientSession

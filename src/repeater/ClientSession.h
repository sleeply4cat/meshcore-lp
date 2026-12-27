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

// Validate both passes of telemHasChanged() before replacing a live subscription.
inline bool subscribe(ClientInfo& c, const uint8_t* data, size_t len, uint16_t scope,
                      uint32_t now, uint16_t limit, uint16_t& timeout) {
  auto& s = c.extra.sensor;
  if (!canSubscribe(c) || !scope || len < 8) return false;
  size_t count = data[7];
  if (!count || count > sizeof(s.min_deltas) || count > len - 8) return false;
  const uint8_t* deltas = data + 8;
  for (size_t i = 0; i < count;) {
    if (count - i < 3) return false;
    size_t size = LPPData::getDataSize(deltas[i + 1]);
    if (size > sizeof(uint32_t) || size + 2 > count - i) return false;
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

} // namespace ClientSession

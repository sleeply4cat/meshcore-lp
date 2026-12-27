#include "mock/flash.h"
#include "repeater/ClientSession.h"
#include <CayenneLPP.h>

// The tests exercise the real ACL file format. Key agreement is outside this fixture.
mesh::Identity::Identity() : pub_key{} {}
mesh::LocalIdentity::LocalIdentity() = default;
void mesh::LocalIdentity::calcSharedSecret(uint8_t* out, const uint8_t*) const {
  memset(out, 0x55, PUB_KEY_SIZE);
}

static mesh::Identity user(uint8_t id) {
  mesh::Identity u;
  u.pub_key[0] = id;
  return u;
}

static void test_login() {
  init_flash();
  mesh::LocalIdentity self;
  Adafruit_LittleFS fs;
  fs.begin();
  ClientACL acl;
  acl.load(&fs, self);
  bool save;
  uint8_t secret[PUB_KEY_SIZE] = {};
  auto login = [&](uint8_t id, const char* pw, uint32_t t = 1) {
    return ClientSession::login(acl, user(id), secret, t, pw, "admin", "reader", "guest", save);
  };
  assert(!login(1, "wrong") && acl.getNumClients() == 0);
  auto guest = login(1, "guest");
  assert(guest && guest->shared_login && !save && !ClientSession::canSubscribe(*guest));
  auto reader = login(2, "reader");
  assert(reader && reader->shared_login && !save && ClientSession::canSubscribe(*reader));
  assert(!reader->isAdmin() && !login(2, "admin")); // replay
  auto admin = login(3, "admin");
  assert(admin && save && admin->isAdmin() && !admin->shared_login);
  assert(login(3, "guest", 2) == admin && admin->isAdmin() && !admin->shared_login);
  assert(login(3, "") == admin && !save);
  assert(acl.applyPermissions(self, user(4).pub_key, PUB_KEY_SIZE, PERM_ACL_READ_ONLY));
  assert(!login(4, "guest")->shared_login);
  assert(login(4, "")->permissions == PERM_ACL_READ_ONLY);
  acl.save(&fs);

  Adafruit_LittleFS reboot;
  reboot.begin();
  acl.load(&reboot, self);
  assert(acl.getNumClients() == 2 && !login(1, "") && !login(2, ""));
  assert(login(3, "")->isAdmin() && login(4, "")->permissions == PERM_ACL_READ_ONLY);
  assert(login(2, "reader") && login(2, "admin", 2)->isAdmin() && save);
  for (int i = 5; i < MAX_CLIENTS + 2; ++i) assert(login(i, "admin"));
  assert(acl.getNumClients() == MAX_CLIENTS && !login(99, "reader"));
  assert(login(4, "")->permissions == PERM_ACL_READ_ONLY);
  assert(acl.applyPermissions(self, user(4).pub_key, PUB_KEY_SIZE, PERM_ACL_GUEST));
  assert(!login(4, ""));
  fs.remove("/s_contacts");
  reboot.remove("/s_contacts");
}

static void test_subscription() {
  using namespace ClientSession;
  ClientInfo c{};
  uint8_t data[24] = {1, 2, 3, 4, 0xff, 0xff, 0, 8, 1, LPP_VOLTAGE, 0, 5, 1, LPP_TEMPERATURE, 0, 2};
  uint16_t timeout = 0;
  auto request = [&](size_t len = 16, uint16_t region = 7) {
    return subscribe(c, data, len, region, 100, 3600, timeout);
  };
  assert(!request()); // guest
  c.permissions = PERM_ACL_READ_ONLY;
  assert(!request(16, 0) && request() && timeout == 3600);
  auto& s = c.extra.sensor;
  assert(s.scope_region_id == 7 && s.push_tag == 0x04030201 && s.min_deltas_len == 8);
  assert(subscribed(c, 3700) && !subscribed(c, 3701));
  s.prev_telem[2] = 55;
  assert(request() && s.prev_telem[2] == 55);
  for (size_t len = 0; len < 16; ++len) assert(!request(len));
  for (uint8_t n : {0, 1, 2, 3, 5, 6, 7, 15, 255}) {
    data[7] = n;
    assert(!request(sizeof(data)));
  }
  data[7] = 8;
  data[9] = LPP_ACCELEROMETER;
  assert(!request() && s.prev_telem[2] == 55 && subscribed(c, 101));
  data[9] = LPP_TEMPERATURE;
  data[4] = 5; data[5] = 0;
  c.permissions = PERM_ACL_ADMIN;
  assert(request() && timeout == 5 && !s.prev_telem[2]);
  assert(subscribed(c, 105) && !subscribed(c, 106));
  c.permissions = PERM_ACL_GUEST;
  assert(!subscribed(c, 101));
  c.permissions = PERM_ACL_READ_ONLY;
  unsubscribe(c);
  assert(!subscribed(c, 101) && !s.push_tag && !s.scope_region_id && !s.expiry_timestamp);
}

static void test_steady_voltage() {
  using namespace ClientSession;
  ClientInfo c{};
  c.permissions = PERM_ACL_READ_ONLY;
  uint8_t request[] = {1, 2, 3, 4, 0x10, 0x0e, 0, 4, 1, LPP_VOLTAGE, 0, 0};
  uint16_t timeout;
  CayenneLPP sample(4);
  // Include 4181 mV, where encoding 418 -> float -> integer used to save 417.
  for (int raw = 0; raw < 4096; ++raw) {
    int mv = int(1.815f * raw);
    if (mv < 3000 || mv > 4200) continue;
    sample.reset();
    assert(sample.addVoltage(1, mv / 1000.0f) == 4);
    unsubscribe(c);
    assert(subscribe(c, request, sizeof(request), 7, 100, 3600, timeout));
    assert(telemetryChanged(c, sample.getBuffer(), sample.getSize()));
    assert(!memcmp(c.extra.sensor.prev_telem, sample.getBuffer(), 4));
    for (int i = 1; i < 60; ++i)
      assert(!telemetryChanged(c, sample.getBuffer(), sample.getSize()));
  }
}

static void test_telemetry_deltas() {
  using namespace ClientSession;
  ClientInfo c{};
  c.permissions = PERM_ACL_READ_ONLY;
  uint8_t request[] = {1, 2, 3, 4, 60, 0, 0, 8, 1, LPP_VOLTAGE, 0, 5, 1, LPP_TEMPERATURE, 0, 2};
  uint16_t timeout;
  assert(subscribe(c, request, sizeof(request), 7, 100, 3600, timeout));
  auto changed = [&](uint16_t voltage, int16_t temp) {
    // Reverse the field order and include another channel of the same type.
    const uint8_t buf[] = {1, LPP_TEMPERATURE, uint8_t(uint16_t(temp) >> 8), uint8_t(temp),
                           2, LPP_VOLTAGE, 0, 0, 1, LPP_VOLTAGE, uint8_t(voltage >> 8), uint8_t(voltage)};
    return telemetryChanged(c, buf, sizeof(buf));
  };
  assert(changed(383, -1));
  assert(!changed(387, 0));
  assert(!changed(388, 1));  // exactly +0.05 V and +0.2 C
  assert(changed(389, 1));   // cumulative change, snapshot both fields
  assert(!changed(384, -1));
  assert(changed(384, -2));
  assert(changed(378, -2));

  // A negative threshold in the second field must leave the live subscription intact.
  request[0] = 9;
  request[11] = 0;
  request[14] = request[15] = 0xff;
  assert(!subscribe(c, request, sizeof(request), 8, 110, 3600, timeout));
  assert(c.extra.sensor.scope_region_id == 7 && c.extra.sensor.push_tag == 0x04030201);
  assert(!changed(379, -2));

  uint8_t wide[] = {1, 2, 3, 4, 60, 0, 0, 6, 1, LPP_GENERIC_SENSOR, 0xff, 0xff, 0xff, 0xfe};
  assert(subscribe(c, wide, sizeof(wide), 7, 100, 3600, timeout));
  uint8_t value[] = {1, LPP_GENERIC_SENSOR, 0xff, 0xff, 0xff, 0xff};
  assert(telemetryChanged(c, value, sizeof(value)));
  memset(value + 2, 0, 4);
  assert(telemetryChanged(c, value, sizeof(value)));
}

int main() {
  test_login();
  test_subscription();
  test_steady_voltage();
  test_telemetry_deltas();
  puts("ACL persistence, login and telemetry subscription tests passed");
}

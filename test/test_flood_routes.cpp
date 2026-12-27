#include "mock/flash.h"
#include "repeater/Blacklist.h"
#include <helpers/SimpleMeshTables.h>
#include <helpers/StaticPoolPacketManager.h>

using namespace mesh;

Identity::Identity() : pub_key{} {}
LocalIdentity::LocalIdentity() = default;
void LocalIdentity::calcSharedSecret(uint8_t*, const uint8_t*) const { abort(); }
bool Identity::verify(const uint8_t*, const uint8_t*, int) const { abort(); }

struct Device : Radio, MillisecondClock, RNG, RTCClock {
  int recvRaw(uint8_t*, int) override { return 0; }
  uint32_t getEstAirtimeFor(int) override { return 20; }
  float packetScore(float, int) override { return 0; }
  bool startSendRaw(const uint8_t*, int) override { return false; }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
  unsigned long getMillis() override { return 100; }
  uint32_t getCurrentTime() override { return 100; }
  void setCurrentTime(uint32_t) override {}
  void random(uint8_t* b, size_t s) override { memset(b, 0, s); }
};

struct Relay : Mesh {
  Blacklist blacklist;
  Relay(Device& d, PacketManager& mgr, MeshTables& t) : Mesh(d, d, d, d, mgr, t) {}
  bool filterRecvFloodPacket(Packet* p) override { return blacklist.reject(*p); }
  bool allowPacketForward(const Packet*) override { return true; }
  using Mesh::onRecvPacket;
};

int main() {
  init_flash();
  Adafruit_LittleFS fs;
  fs.begin();
  Device dev;
  StaticPoolPacketManager pool(12);
  SimpleMeshTables known;
  Relay relay(dev, pool, known);
  char cmd[] = "blacklist path add AABB", reply[150];
  assert(relay.blacklist.command(fs, cmd, reply) && !strcmp(reply, "OK"));

  Packet blocked;
  blocked.header = (PAYLOAD_TYPE_GRP_TXT << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  blocked.payload_len = 19;
  memset(blocked.payload, 9, blocked.payload_len);
  blocked.setPathHashSizeAndCount(2, 1);
  memcpy(blocked.path, "\xAA\xBB", 2);
  Packet mixed = blocked, clean = blocked, duplicate = blocked;
  mixed.setPathHashSizeAndCount(2, 2);
  memcpy(mixed.path + 2, "\xCC\xDD", 2);
  memcpy(clean.path, "\xCC\xDD", 2);
  memcpy(duplicate.path, "\xEE\xFF", 2);
  for (auto p : {&blocked, &mixed, &clean, &duplicate}) pool.queueInbound(p, 100);

  // The blocked relay may be the last hop or appear earlier in the path.
  for (int i = 0; i < 2; ++i) {
    assert(relay.onRecvPacket(pool.getNextInbound(100)) == ACTION_RELEASE);
    assert(!known.wasSeen(&clean));
  }
  assert(relay.onRecvPacket(pool.getNextInbound(100)) > ACTION_MANUAL_HOLD);
  assert(known.getNumFloodDups() == 0);
  assert(relay.onRecvPacket(pool.getNextInbound(100)) == ACTION_RELEASE);
  assert(known.getNumFloodDups() == 1);
  assert(!pool.getNextInbound(100));
  puts("Alternate flood routes and duplicate detection passed");
}

#include "mock/flash.h"
#include "repeater/Blacklist.h"
#include "repeater/SerialCommand.h"
#include <Utils.h>

static std::string cli(Blacklist& bl, Adafruit_LittleFS& fs, std::string command) {
  char reply[150];
  assert(bl.command(fs, command.data(), reply));
  assert(strlen(reply) < sizeof(reply));
  return reply;
}

static void group(mesh::Packet& p, const char* name) {
  uint8_t key[PUB_KEY_SIZE] = {};
  mesh::Utils::sha256(key, CIPHER_KEY_SIZE, (const uint8_t*)name, strlen(name));
  mesh::Utils::sha256(p.payload, 1, key, CIPHER_KEY_SIZE);
  uint8_t value[16] = {1, 2, 3};
  p.header = (PAYLOAD_TYPE_GRP_TXT << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  p.payload_len = 1 + mesh::Utils::encryptThenMAC(key, p.payload + 1, value, sizeof(value));
}

static void test_serial_command() {
  SerialCommand line;
  std::string batch = "blacklist path add ";
  for (int i = 0; i < 14; ++i) batch += "01234567,";
  batch += "1234,345678,AABB";
  assert(batch.size() == 161);
  for (char c : batch) line.feed(c);
  assert(line.feed(8) == SerialCommand::Ignore);
  assert(line.feed('\r') == SerialCommand::TooLong);
  line.reset();
  for (int i = 0; i < 159; ++i) assert(line.feed('A') == SerialCommand::Echo);
  assert(line.feed(127) == SerialCommand::Erase);
  assert(line.feed('B') == SerialCommand::Echo);
  assert(line.feed('\r') == SerialCommand::Ready && strlen(line.data()) == 159);
  line.reset();
  assert(line.feed('\n') == SerialCommand::Ignore);
  assert(line.feed('\r') == SerialCommand::Ignore);
}

int main() {
  test_serial_command();
  init_flash();
  Adafruit_LittleFS fs;
  fs.begin();
  Blacklist bl;
  assert(bl.load(fs));
  const auto empty_bytes = fs.usedBytes();
  auto run = [&](const std::string& s) { return cli(bl, fs, "blacklist " + s); };
  char other[] = "clock", reply[150];
  assert(!bl.command(fs, other, reply));
  assert(run("path list") == "-none-" && !fs.exists("/lp_blacklist"));
  mesh::Packet p;
  p.header = (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  p.setPathHashSizeAndCount(2, 3);
  memcpy(p.path, "\x01\x02\xAA\xBB\x03\x04", 6);
  assert(!bl.reject(p));
  assert(run("path add aabb,01xx").find("Err") == 0 && run("path list") == "-none-");
  assert(run("path add aabb,12345678") == "OK" && fs.commitCount() == 1);
  assert(run("path add AABB") == "OK" && fs.commitCount() == 1);
  assert(run("path list") == "AABB,12345678" && run("path list 1") == "12345678");
  assert(bl.reject(p));
  p.header = (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT) | ROUTE_TYPE_DIRECT;
  assert(!bl.reject(p));
  p.header = (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT) | ROUTE_TYPE_TRANSPORT_FLOOD;
  p.setPathHashSizeAndCount(1, 3);
  assert(bl.reject(p));  // an AA wire hash also matches AABB in the reference implementation
  p.setPathHashSizeAndCount(3, 63);
  assert(!bl.reject(p));
  p.setPathHashSizeAndCount(3, 0);
  assert(!bl.reject(p));
  assert(run("chan add #test,AF") == "OK");
  assert(run("chan list") == "#test,AF");
  group(p, "#test");
  assert(bl.reject(p));
  p.header = (PAYLOAD_TYPE_GRP_DATA << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  assert(bl.reject(p));
  p.payload[1] ^= 1;
  assert(!bl.reject(p));  // matching hash, invalid MAC
  // Two distinct hashtag channels with the same wire hash.
  const uint8_t hash = p.payload[0];
  group(p, "#lpcheck769");
  assert(p.payload[0] == hash && !bl.reject(p));
  p.payload[0] = 0xaf;
  assert(bl.reject(p));   // explicit hash filter
  p.header = (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT) | ROUTE_TYPE_FLOOD;
  assert(!bl.reject(p));  // channel rules never match private data
  assert(run("stats") == "path=2 chan=3");
  for (auto bad : {"chan add ABCD", "chan add #", "chan add a0,", "chan add ,ab",
                   "chan add #a,#b,## x", "chan add #1234567890123456789012345678901",
                   "path add 1", "path add AABBCCDDEE", "path list -1", "path list 1x"})
    assert(run(bad).find("Err") == 0);
  assert(run("chan list") == "#test,AF");
  assert(run("path rem AABB,12345678") == "OK" && run("path list") == "-none-");
  assert(run("chan rem af") == "OK");
  assert(run("chan add #тест") == "OK");
  assert(run("chan list") == "#test,#тест");

  Adafruit_LittleFS reboot;
  reboot.begin();
  Blacklist restored;
  assert(restored.load(reboot));
  assert(cli(restored, reboot, "blacklist chan list") == "#test,#тест");
  assert(cli(restored, reboot, "blacklist stats") == "path=0 chan=0");
  group(p, "#тест");
  assert(restored.reject(p));
  reboot.remove("/lp_blacklist");

  assert(run("chan clear") == "OK" && run("chan list") == "-none-");
  assert(!fs.exists("/lp_blacklist") && fs.usedBytes() == empty_bytes);
  const uint8_t legacy_empty[633] = {1};
  assert(fs.replaceFile("/lp_blacklist", legacy_empty, sizeof(legacy_empty)));
  assert(bl.load(fs) && fs.usedBytes() == empty_bytes);
  for (int i = 0; i < 30; ++i) {
    char cmd[40];
    snprintf(cmd, sizeof(cmd), "path add %08X", i);
    assert(run(cmd) == "OK");
  }
  assert(run("path add FF").find("Err") == 0);
  assert(run("path list").find("next:") != std::string::npos);
  assert(run("path list 29") == "0000001D");
  assert(run("path clear") == "OK");
  for (int i = 0; i < 15; ++i)
    assert(run("chan add #0123456789012345678901234567" + std::to_string(i)) == "OK");
  assert(run("chan add 01").find("Err") == 0);
  assert(run("chan list").find("next:") != std::string::npos);
  assert(run("chan clear") == "OK");

  // A failed replacement must leave the old in-memory file and all other files usable.
  uint8_t old[] = {1,2,3};
  assert(fs.replaceFile("/prefs.json", old, sizeof(old)));
  static uint8_t large[12288] = {};
  assert(!fs.replaceFile("/prefs.json", large, sizeof(large)));
  auto f = fs.open("/prefs.json");
  assert(f.size() == sizeof(old) && f.read() == 1);
  f.close();
  assert(!fs.exists("/lp_blacklist"));
  assert(fs.replaceFile("/filler", large, 11900));
  assert(run("path add AA").find("Err") == 0 && !fs.exists("/lp_blacklist"));
  assert(run("path list") == "-none-");
  fs.remove("/filler");
  assert(run("path add AB") == "OK");
  // Interrupt a commit before the inactive bank's header is written.
  if (!setjmp(power_loss)) {
    write_budget = 6;
    fs.removeAtomic("/lp_blacklist");
    assert(false);
  }
  write_budget = -1;
  Adafruit_LittleFS after_cut;
  after_cut.begin();
  Blacklist saved;
  assert(saved.load(after_cut) && cli(saved, after_cut, "blacklist path list") == "AB");
  assert(after_cut.exists("/prefs.json"));
  assert(after_cut.replaceFile("/lp_blacklist", old, sizeof(old)));
  Blacklist damaged;
  assert(!damaged.load(after_cut));
  assert(cli(damaged, after_cut, "blacklist path list").find("Err") == 0);
  uint8_t future[633] = {2};
  assert(after_cut.replaceFile("/lp_blacklist", future, sizeof(future)));
  Blacklist unsupported;
  assert(!unsupported.load(after_cut));
  auto commits = after_cut.commitCount();
  for (auto command : {"blacklist stats", "blacklist chan add AB", "blacklist path clear"})
    assert(cli(unsupported, after_cut, command).find("Err") == 0);
  assert(after_cut.commitCount() == commits);
  auto retained = after_cut.open("/lp_blacklist");
  assert(retained.size() == sizeof(future) && retained.read() == 2);
  retained.close();
  assert(after_cut.removeAtomic("/lp_blacklist"));
  assert(unsupported.load(after_cut));
  assert(cli(unsupported, after_cut, "blacklist path add AA") == "OK");
  assert(cli(unsupported, after_cut, "blacklist path rem AA") == "OK");
  Adafruit_LittleFS cleared;
  cleared.begin();
  assert(!cleared.exists("/lp_blacklist") && cleared.exists("/prefs.json"));
  puts("Manual blacklist CLI, flood filtering and persistence tests passed");
}

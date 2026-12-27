// Host test: node prefs file compatibility and the radio CLI commands (MeshCore CommonRadioPrefs).
#include <Arduino.h>
#include <helpers/CommonCLI.h>
#include <helpers/ReplyEchoGuard.h>
#include <helpers/UTF8Helpers.h>
#include <helpers/RoutingPolicy.h>
#include "target.h"
#include <string>
#include <stdio.h>
#include <assert.h>
MockRadio radio_driver;
struct Cap : public Stream { std::string s; size_t pos = 0;
  size_t write(uint8_t c) override { s += (char)c; return 1; }
  size_t write(const uint8_t* b, size_t n) override { s.append((const char*)b, n); return n; }
  int available() override { return (int)(s.size() - pos); } int read() override { return pos < s.size() ? (uint8_t)s[pos++] : -1; }
  int peek() override { return pos < s.size() ? (uint8_t)s[pos] : -1; } };
// /prefs.json as written by v1.17.1-lp1 (MeshCore 1.17.1 serializer)
static const char* PREFS_1171 = "{name:\"Test Node\",pass:\"secretpw\",guest:\"\",owner:\"\",adv_int:120,f_adv_int:12,lat:10.500000,lon:20.250000,radio:{freq:868.8560,bw:62.5000,sf:7,cr:7,cad:1,int_thr:0,rxgain:1,fem_rxgain:0,fem_txgain:0,tx:22,af:1.0000,rxdelay:0,f_txdelay:0.5000,d_txdelay:0.3000,agc_int:2,hash_mode:1,multi_ack:1},bridge:{en:0,delay:0,src:0,baud:0,ch:0,secret:\"\"},gps:{en:0,int:0,adv_loc:0},repeat:{disable:0,f_max:64,f_max_uns:0,f_max_adv:0,loop:0},room:{rd_only:0},power:{adc_mult:1.7240,pwr_sav_en:0}}";
static int fails = 0;
static char cmdbuf[180];
static const char* C(const char* c) { memset(cmdbuf, 0, sizeof cmdbuf); strcpy(cmdbuf, c); return cmdbuf; }
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static void checkFields(NodePrefs& p, const char* tag) {
  printf("[%s] name=%s pass=%s freq=%.3f bw=%.1f sf=%d cr=%d tx=%d hash=%d cad=%d agc=%d adv=%d fadv=%d mult=%.3f loop=%d fwdoff=%d\n", tag,
    p.node_name, p.password, p.freq, p.bw, p.sf, p.cr, p.tx_power_dbm, p.path_hash_mode, p.cad_enabled, p.agc_reset_interval,
    p.advert_interval, p.flood_advert_interval, p.adc_multiplier, p.loop_detect, p.disable_fwd);
  CHECK(strcmp(p.node_name, "Test Node") == 0); CHECK(strcmp(p.password, "secretpw") == 0);
  CHECK(p.freq > 868.85f && p.freq < 868.86f); CHECK(p.bw == 62.5f); CHECK(p.sf == 7); CHECK(p.cr == 7); CHECK(p.tx_power_dbm == 22);
  CHECK(p.path_hash_mode == 1); CHECK(p.cad_enabled == 1); CHECK(p.agc_reset_interval == 2); CHECK(p.advert_interval == 120);
  CHECK(p.flood_advert_interval == 12); CHECK(p.adc_multiplier > 1.72f && p.adc_multiplier < 1.73f); CHECK(p.disable_fwd == 0);
}
int main() {
  // 1. Legacy settings must survive an upgrade without enabling a new password.
  Cap in; in.s = PREFS_1171; NodePrefs p; p.loop_detect = 1;  // constructor default would be MINIMAL in MyMesh
  CHECK(p.loadSerial(in)); checkFields(p, "old->new");
  CHECK(p.loop_detect == 0 && !p.ro_password[0]);
  // 1.18 appended a custom object to the 1.17.1 file.
  Cap in18;
  in18.s = std::string(PREFS_1171, strlen(PREFS_1171) - 1) + R"(,custom:{foo:"12"}})";
  NodePrefs prev;
  CHECK(prev.loadSerial(in18)); checkFields(prev, "1.18->1.19");
  char custom[16];
  CHECK(prev.getCustom()->getByKey("foo", custom, sizeof(custom) - 1));
  CHECK(strcmp(custom, "12") == 0 && !prev.ro_password[0] && prev.gps_first_fix == -1);
  // 2. Save and reload the 1.19 fields.
  strcpy(p.ro_password, "observer");
  p.getGpsPrefs()->setGpsPeriod(90);
  p.getGpsPrefs()->setFirstFixTimeout(120);
  CHECK(p.isDirty());
  Cap out; CHECK(p.saveSerial(out)); printf("new: %s\n", out.s.c_str()); CHECK(out.s.find("custom:{}") != std::string::npos);
  NodePrefs q; CHECK(q.loadSerial(out)); checkFields(q, "new->new");
  CHECK(strcmp(q.ro_password, "observer") == 0 && q.gps_period == 90 && q.gps_first_fix == 120);
  // 3. radio commands now handled by CommonRadioPrefs
  CommonRadioPrefs* r = q.getRadioPrefs(); char reply[160];
  q.clearDirty();
  CHECK(r->handleCommand(C("get tx"), 0, reply)); printf("get tx -> %s\n", reply); CHECK(strcmp(reply, "> 22") == 0);
  CHECK(r->handleCommand(C("set tx -9"), 0, reply)); CHECK(radio_driver.tx == -9); CHECK(q.isDirty());
  r->handleCommand(C("get tx"), 0, reply); printf("after set tx -9 -> %s\n", reply); CHECK(strcmp(reply, "> -9") == 0);
  r->handleCommand(C("set tx 22"), 0, reply);
  float af0 = q.airtime_factor;
  r->handleCommand(C("set af nan"), 0, reply); printf("set af nan -> %s\n", reply); CHECK(q.airtime_factor == af0);
  r->handleCommand(C("set dutycycle inf"), 0, reply); printf("set dutycycle inf -> %s\n", reply); CHECK(q.airtime_factor == af0);
  r->handleCommand(C("set af 2"), 0, reply); CHECK(q.airtime_factor == 2.0f);
  r->handleCommand(C("set radio 869.618,62.5,8,8"), 0, reply); printf("set radio -> %s\n", reply); CHECK(q.sf == 8 && q.cr == 8);
  r->handleCommand(C("get radio"), 0, reply); printf("get radio -> %s\n", reply);
  r->handleCommand(C("set agc.reset.interval 9999"), 0, reply); printf("agc 9999 -> %s (field %d)\n", reply, q.agc_reset_interval);
  r->handleCommand(C("set path.hash.mode 2"), 0, reply); CHECK(q.path_hash_mode == 2);
  CHECK(!r->handleCommand(C("set repeat on"), 0, reply));   // not a radio command
  // 4. custom keys round trip
  q.getCustom()->setByKey("foo", "12");
  Cap o2; q.saveSerial(o2); printf("with custom: ...%s\n", o2.s.c_str() + o2.s.find("custom"));
  NodePrefs w; CHECK(w.loadSerial(o2)); char v[16]; CHECK(w.getCustom()->getByKey("foo", v, sizeof v - 1)); CHECK(strcmp(v, "12") == 0);
  CHECK(w.sf == 8 && w.tx_power_dbm == 22 && w.path_hash_mode == 2);
  // 5. Repeater 1.19 accepts padded UTF-8 CLI messages, filters echoes and treats scope 0 as unscoped.
  const uint8_t msg[] = {1,2,3,4,0,'a',0xd0,0x9a,0,0};
  CHECK(mesh::isValidUtf8TextAndPadding(msg + 5, sizeof(msg) - 5));
  CHECK(!mesh::isValidUtf8TextAndPadding(msg + 5, 2));
  ReplyEchoGuard echo;
  CHECK(!echo.matches(msg, 8));
  echo.note(msg, 8);
  CHECK(echo.matches(msg, 8));
  mesh::Packet pkt{};
  pkt.header = ROUTE_TYPE_TRANSPORT_FLOOD | (PAYLOAD_TYPE_RESPONSE << PH_TYPE_SHIFT);
  pkt.setPathHashSizeAndCount(1, 1);
  pkt.transport_codes[0] = 0;
  CHECK(mesh::isFloodHopLimitExceeded(&pkt, 64, 1, 8));
  pkt.transport_codes[0] = 1;
  CHECK(!mesh::isFloodHopLimitExceeded(&pkt, 64, 1, 8));
  printf(fails ? "FAILED %d\n" : "ALL OK\n", fails); return fails != 0;
}

/*
 * Dimplex register-dump tool (M5Stack Atom Lite, NimBLE) — for empirically mapping
 * what the remote changes. On each boot it pairs and dumps EVERY readable register.
 *
 * Workflow to identify a setting (e.g. volume):
 *   1. Power on Atom -> it prints "===DUMP===" with all registers (snapshot A).
 *   2. Unplug the Atom (frees the fire's BLE connection).
 *   3. On the REMOTE, change ONE setting (e.g. volume 03 -> 06).
 *   4. Plug the Atom back in -> it prints snapshot B.
 *   5. Diff A vs B -> the register(s) that changed = that setting.
 */
#include <Arduino.h>
#include <NimBLEDevice.h>

static const uint32_t PASSKEY = 695737;  // cracked from our remote
#define FP_NAME_MATCH "Dimplex"        // auto-detect the fire by advertised name ("FI####<Dimplex>")
static NimBLEClient *g_client = nullptr;
static volatile bool g_connected = false, g_paired = false;
static bool g_dumped = false;
static int g_fails = 0;

class CB : public NimBLEClientCallbacks {
  void onConnect(NimBLEClient *) override { g_connected = true; Serial.println("[cb] connected"); }
  void onDisconnect(NimBLEClient *, int reason) override { Serial.printf("[cb] disconnected reason=%d (0x%x)\n", reason, reason); g_connected = g_paired = false; g_dumped = false; }
  void onPassKeyEntry(NimBLEConnInfo &ci) override { Serial.println("[cb] fire asked for passkey -> sending"); NimBLEDevice::injectPassKey(ci, PASSKEY); }
  void onConfirmPasskey(NimBLEConnInfo &ci, uint32_t pk) override { Serial.printf("[cb] numeric comparison %06u\n", pk); NimBLEDevice::injectConfirmPasskey(ci, true); }
  void onAuthenticationComplete(NimBLEConnInfo &ci) override { g_paired = ci.isEncrypted(); Serial.printf("[sec] auth complete encrypted=%d authenticated=%d\n", ci.isEncrypted(), ci.isAuthenticated()); }
};

static String hx(const NimBLEAttValue &v) {
  String s; for (size_t i = 0; i < v.length(); i++) { char b[3]; sprintf(b, "%02x", v[i]); s += b; } return s;
}

// Scan for a fireplace by advertised name (so no hardcoded per-unit address).
static bool discoverFireplace(NimBLEAddress &out) {
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);
  NimBLEScanResults res = scan->getResults(4000, false);
  bool found = false;
  for (int i = 0; i < res.getCount(); i++) {
    const NimBLEAdvertisedDevice *d = res.getDevice(i);
    if (String(d->getName().c_str()).indexOf(FP_NAME_MATCH) < 0) continue;
    Serial.printf("[scan] %s name='%s' rssi=%d connectable=%d\n", d->getAddress().toString().c_str(), d->getName().c_str(), d->getRSSI(), d->isConnectable());
    { auto pl = d->getPayload(); Serial.printf("[scan] advType=%d payload(adv+scanrsp)=", d->getAdvType()); for (auto c : pl) Serial.printf("%02x", c); Serial.println(); }
    if (!found) { out = d->getAddress(); found = true; }
  }
  scan->clearResults();
  return found;
}

static void dumpAll() {
  Serial.println("===DUMP START===");
  for (auto *s : g_client->getServices(true)) {
    Serial.printf("SERVICE uuid=%s handles 0x%04x-0x%04x\n", s->getUUID().toString().c_str(), s->getStartHandle(), s->getEndHandle());
    for (auto *c : s->getCharacteristics(true)) {
      Serial.printf("  char h=0x%04x uuid=%s R%d W%d WnR%d N%d I%d\n", c->getHandle(), c->getUUID().toString().c_str(), c->canRead(), c->canWrite(), c->canWriteNoResponse(), c->canNotify(), c->canIndicate());
      if (!c->canRead()) continue;
      NimBLEAttValue v = c->readValue();
      Serial.printf("h=0x%04x uuid=%s val=%s\n", c->getHandle(), c->getUUID().toString().c_str(), hx(v).c_str());
    }
  }
  Serial.println("===DUMP END===");
}

void setup() {
  Serial.begin(115200); delay(600);
  Serial.println("\nDimplex register-dump tool starting...");
  NimBLEDevice::init("dimplex-dump");
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  NimBLEDevice::setSecurityAuth(false, true, false);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_KEYBOARD_DISPLAY);
  Serial.printf("[me] own address %s type %d\n", NimBLEDevice::getAddress().toString().c_str(), NimBLEDevice::getAddress().getType());
}

void loop() {
  if (g_fails >= 1) { static bool said=false; if(!said){Serial.println("[ble] stopped after 1 attempt");said=true;} delay(1000); return; }
  if (!g_connected) {
    g_client = g_client ? g_client : NimBLEDevice::createClient();
    g_client->setClientCallbacks(new CB(), false);
    NimBLEAddress target;
    if (!discoverFireplace(target)) { Serial.println("[ble] no fireplace found, retrying"); delay(2000); return; }
    Serial.printf("[ble] connecting to %s (addr type %d)...\n", target.toString().c_str(), target.getType());
    g_client->setConnectionParams(24, 40, 0, 600);   // 30-50ms interval, 6s supervision timeout
    g_client->setConnectTimeout(10000);
    bool ok = g_client->connect(target);
    Serial.printf("[ble] connect=%d lastErr=%d\n", ok, g_client->getLastError());
    if (ok) { ok = g_client->secureConnection(); Serial.printf("[ble] secure=%d lastErr=%d\n", ok, g_client->getLastError()); }
    if (ok) {
      Serial.println("[ble] paired");
    } else { g_fails++; Serial.printf("[ble] connect/pair failed (attempt %d/3)\n", g_fails); if (g_client->isConnected()) g_client->disconnect(); delay(3000); return; }
  }
  if (g_connected && g_paired && !g_dumped) { dumpAll(); g_dumped = true; Serial.println("[ble] dump complete - unplug to let the remote change a setting, then replug"); }
  delay(200);
}

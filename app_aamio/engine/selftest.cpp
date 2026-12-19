#include "selftest.h"

#include <stdio.h>
#include <string.h>

#include <new>

#include "carry.h"
#include "test_vectors.h"

using namespace carry;

static void (*P)(const char*);
static int fails;

static void check(const char* name, bool ok) {
  char b[120];
  snprintf(b, sizeof(b), "%s %s", ok ? "PASS" : "FAIL", name);
  P(b);
  if (!ok) fails++;
}

// The randomness the vectors were made with, handed out in the order the device asks for it.
static const uint8_t* sealQ[4];
static const uint8_t* chalQ[1];
static const uint8_t* sessQ[1];
static int sealI, chalI, sessI;

static void rnd(int purpose, uint8_t* out, size_t n) {
  const uint8_t* src = nullptr;
  if (purpose == RND_SEAL && sealI < 4) src = sealQ[sealI++];
  else if (purpose == RND_CHALLENGE && chalI < 1) src = chalQ[chalI++];
  else if (purpose == RND_SESSION && sessI < 1) src = sessQ[sessI++];
  if (src) {
    memcpy(out, src, n);
  } else {
    memset(out, 0xEE, n);
    P("FAIL unexpected request for randomness");
    fails++;
  }
}
static uint64_t count() { return TV_A_CHAL_COUNT; }

static uint8_t delivered[MAX_CONTENT];
static int deliveredLen, deliveries, confirmed;
static uint32_t confirmedCtr;
static void msg(const uint8_t* c, int n) {
  memcpy(delivered, c, n);
  deliveredLen = n;
  deliveries++;
}
static void sent(uint32_t ctr, bool ok) {
  if (ok) {
    confirmed++;
    confirmedCtr = ctr;
  }
}
static void lg(const char* t) {
  char b[200];
  snprintf(b, sizeof(b), "  log: %s", t);
  P(b);
}

static Keys dev;
static Peer pc;
static Machine* mp = nullptr;
static Reassembly* rp = nullptr;
static uint8_t env[MAX_ENV];

static void feed(const TvBytes* fr, int n, uint32_t now) {
  for (int i = 0; i < n; i++) {
    int l = rp->add(fr[i].p, fr[i].n, now, env, sizeof(env));
    if (l > 0) mp->receive(env, l, now);
    else if (l < 0) P("  frame dropped");
  }
}

static bool popIs(const uint8_t* want, int wl) {
  int l = 0;
  if (!mp->pop(env, &l)) return false;
  return l == wl && memcmp(env, want, wl) == 0;
}

bool carrySelftest(void (*print)(const char*)) {
  P = print;
  // On the heap only while the test runs: 14 KB the Echo needs for sound and Bluetooth the rest of the time.
  mp = new (std::nothrow) Machine;
  rp = new (std::nothrow) Reassembly;
  if (!mp || !rp) {
    delete mp;
    delete rp;
    P("SELFTEST not enough memory to run");
    return false;
  }
  fails = 0;
  sealI = chalI = sessI = 0;
  deliveries = confirmed = 0;
  sealQ[0] = TV_A_CHAL_SEAL;
  sealQ[1] = TV_B_ASK_SEAL;
  sealQ[2] = TV_B_OPEN_SEAL;
  sealQ[3] = TV_B_MSG_SEAL;
  chalQ[0] = TV_A_CHAL_RND32;
  sessQ[0] = TV_B_SESSION;

  check("sodium init", init());
  check("keys from seed", keysFromSeed(TV_DEV_SEED, &dev));
  check("device pk", !memcmp(dev.pk, TV_DEV_PK, 32));
  check("device x25519 sk", !memcmp(dev.xsk, TV_DEV_XSK, 32));
  check("device x25519 pk", !memcmp(dev.xpk, TV_DEV_XPK, 32));
  check("device hint", !memcmp(dev.hint, TV_DEV_HINT, 4));
  char key[50];
  base64url(dev.pk, 32, key);
  check("device key string", !strcmp(key, TV_DEV_KEY));
  uint8_t pcpk[32];
  check("pc key string", unbase64url(TV_PC_KEY, pcpk, 32) == 32 && !memcmp(pcpk, TV_PC_PK, 32));
  check("pc peer", peerFromPk(TV_PC_PK, &pc));

  Hooks h = {rnd, count, msg, sent, lg};
  mp->begin(&dev, &pc, h);
  rp->clear();

  // A: the PC asks, we challenge, it opens, sends, we give the receipt
  feed(TV_A_ASK, TV_A_ASK_N, 10);
  {
    int l = 0;
    bool got = mp->pop(env, &l);
    check("A: CHALLENGE bytes", got && l == (int)sizeof(TV_A_CHAL_ENV) && !memcmp(env, TV_A_CHAL_ENV, l));
    static uint8_t fr[MAX_FRAMES][FRAME_MAX];
    int lens[MAX_FRAMES];
    int n = got ? split(env, l, fr, lens, MAX_FRAMES) : -1;
    bool ok = n == TV_A_CHAL_FRAMES_N;
    for (int i = 0; ok && i < n; i++) ok = lens[i] == TV_A_CHAL_FRAMES[i].n && !memcmp(fr[i], TV_A_CHAL_FRAMES[i].p, lens[i]);
    check("A: CHALLENGE frames", ok);
  }
  feed(TV_A_OPEN, TV_A_OPEN_N, 60);
  check("A: OPEN gives no answer", mp->queued() == 0);
  feed(TV_A_MSG, TV_A_MSG_N, 120);
  check("A: MESSAGE delivered",
        deliveries == 1 && deliveredLen == (int)sizeof(TV_A_CONTENT) && !memcmp(delivered, TV_A_CONTENT, deliveredLen));
  check("A: RECEIPT bytes", popIs(TV_A_RCPT_ENV, sizeof(TV_A_RCPT_ENV)));

  // the same MESSAGE again: nothing delivered, the identical receipt
  feed(TV_A_MSG, TV_A_MSG_N, 200);
  check("dup: not delivered again", deliveries == 1);
  check("dup: same RECEIPT bytes", popIs(TV_A_RCPT_ENV, sizeof(TV_A_RCPT_ENV)));

  // C: counter 2 in A's session, three frames
  feed(TV_C_MSG, TV_C_MSG_N, 300);
  check("C: MESSAGE delivered",
        deliveries == 2 && deliveredLen == (int)sizeof(TV_C_CONTENT) && !memcmp(delivered, TV_C_CONTENT, deliveredLen));
  check("C: RECEIPT bytes", popIs(TV_C_RCPT_ENV, sizeof(TV_C_RCPT_ENV)));

  // B: we send to the PC
  check("B: send accepted", mp->send(TV_B_CONTENT, sizeof(TV_B_CONTENT), 400));
  check("B: ASK bytes", popIs(TV_B_ASK_ENV, sizeof(TV_B_ASK_ENV)));
  feed(TV_B_CHAL, TV_B_CHAL_N, 450);
  check("B: OPEN bytes", popIs(TV_B_OPEN_ENV, sizeof(TV_B_OPEN_ENV)));
  check("B: MESSAGE bytes", popIs(TV_B_MSG_ENV, sizeof(TV_B_MSG_ENV)));
  feed(TV_B_RCPT, TV_B_RCPT_N, 500);
  check("B: RECEIPT confirms message 1", confirmed == 1 && confirmedCtr == 1);
  check("all injected randomness used", sealI == 4 && chalI == 1 && sessI == 1);

  char b[64];
  snprintf(b, sizeof(b), "SELFTEST %s, %d failures", fails ? "FAILED" : "OK", fails);
  P(b);
  delete mp;
  delete rp;
  mp = nullptr;
  rp = nullptr;
  return fails == 0;
}

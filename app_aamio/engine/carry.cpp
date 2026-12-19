// aamio-carry-v1 for the Atom Echo. See carry.h and docs/earshot-link-spec.md (sections 2-4).
#include "carry.h"

#include <sodium.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace carry {

static const uint8_t MAGIC[4] = {'A', 'M', 'C', '1'};
static const char DOMAIN_L[] = "aamio-carry-v1\n";              // 15
static const char NONCE_L[] = "aamio-carry-v1 nonce\n";         // 21
static const char ESK_L[] = "aamio-carry-v1 esk\n";             // 19
static const char CHALLENGE_L[] = "aamio-carry-v1 challenge\n"; // 25
static const char RECEIPT_L[] = "aamio-carry-v1 receipt\n";     // 23

static void put16(uint8_t* p, uint16_t v) {
  p[0] = v >> 8;
  p[1] = (uint8_t)v;
}
static void put32(uint8_t* p, uint32_t v) {
  p[0] = v >> 24;
  p[1] = v >> 16;
  p[2] = v >> 8;
  p[3] = (uint8_t)v;
}
static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// ---------------------------------------------------------------- keys

bool init() { return sodium_init() >= 0; }

void sha256(const uint8_t* d, size_t n, uint8_t out[32]) { crypto_hash_sha256(out, d, n); }

bool keysFromSeed(const uint8_t seed[32], Keys* k) {
  memcpy(k->seed, seed, 32);
  if (crypto_sign_seed_keypair(k->pk, k->sk, seed) != 0) return false;
  if (crypto_sign_ed25519_sk_to_curve25519(k->xsk, k->sk) != 0) return false;
  crypto_scalarmult_base(k->xpk, k->xsk);
  uint8_t h[32];
  sha256(k->pk, 32, h);
  memcpy(k->hint, h, 4);
  return true;
}

bool peerFromPk(const uint8_t pk[32], Peer* p) {
  memcpy(p->pk, pk, 32);
  if (crypto_sign_ed25519_pk_to_curve25519(p->xpk, pk) != 0) return false;
  uint8_t h[32];
  sha256(pk, 32, h);
  memcpy(p->hint, h, 4);
  return true;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

int base64url(const uint8_t* d, int n, char* out) {
  int o = 0;
  for (int i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)d[i] << 16;
    if (i + 1 < n) v |= (uint32_t)d[i + 1] << 8;
    if (i + 2 < n) v |= d[i + 2];
    out[o++] = B64[(v >> 18) & 63];
    out[o++] = B64[(v >> 12) & 63];
    if (i + 1 < n) out[o++] = B64[(v >> 6) & 63];
    if (i + 2 < n) out[o++] = B64[v & 63];
  }
  out[o] = 0;
  return o;
}

int unbase64url(const char* s, uint8_t* out, int cap) {
  uint32_t acc = 0;
  int bits = 0, n = 0;
  for (; *s; s++) {
    char c = *s;
    int v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '-' || c == '+') v = 62;
    else if (c == '_' || c == '/') v = 63;
    else if (c == '=' || c == ' ' || c == '\r' || c == '\n') continue;
    else return -1;
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (n >= cap) return -1;
      out[n++] = (uint8_t)(acc >> bits);
    }
  }
  return n;
}

// ---------------------------------------------------------------- envelopes

static uint8_t sHead[24 + MAX_CONTENT];
static uint8_t sSigned[15 + 32 + 32 + 17 + 41 + 24 + MAX_CONTENT];
static uint8_t sInner[24 + MAX_CONTENT + 64];

static void boxNonce(const uint8_t epk[32], const uint8_t rxpk[32], uint8_t nonce[24]) {
  crypto_hash_sha512_state st;
  uint8_t h[64];
  crypto_hash_sha512_init(&st);
  crypto_hash_sha512_update(&st, (const uint8_t*)NONCE_L, 21);
  crypto_hash_sha512_update(&st, epk, 32);
  crypto_hash_sha512_update(&st, rxpk, 32);
  crypto_hash_sha512_final(&st, h);
  memcpy(nonce, h, 24);
}

static int bindBytes(const uint8_t* bindNonce, uint8_t bind[17]) {
  if (!bindNonce) {
    bind[0] = 0;
    return 1;
  }
  bind[0] = 0x10;
  memcpy(bind + 1, bindNonce, 16);
  return 17;
}

int seal(const Keys& me, const Peer& to, uint8_t kind, uint8_t flags, const uint8_t session[8], uint32_t counter,
         uint32_t deadline, const uint8_t* content, int n, const uint8_t* bindNonce, const uint8_t rnd[32], uint8_t* out,
         int cap) {
  if (n < 0 || n > MAX_CONTENT || 147 + n > cap) return -1;
  uint8_t* head = sHead;
  head[0] = kind;
  head[1] = flags;
  memcpy(head + 2, me.hint, 4);
  memcpy(head + 6, session, 8);
  put32(head + 14, counter);
  put32(head + 18, deadline);
  put16(head + 22, (uint16_t)n);
  if (n) memcpy(head + 24, content, n);
  int hl = 24 + n;
  uint8_t bind[17];
  int bl = bindBytes(bindNonce, bind);

  uint8_t h64[64], esk[32], epk[32];
  crypto_hash_sha512_state st;
  crypto_hash_sha512_init(&st);
  crypto_hash_sha512_update(&st, (const uint8_t*)ESK_L, 19);
  crypto_hash_sha512_update(&st, me.seed, 32);
  crypto_hash_sha512_update(&st, rnd, 32);
  crypto_hash_sha512_update(&st, to.pk, 32);
  crypto_hash_sha512_update(&st, bind, bl);
  crypto_hash_sha512_update(&st, head, hl);
  crypto_hash_sha512_final(&st, h64);
  memcpy(esk, h64, 32);
  crypto_scalarmult_base(epk, esk);

  memcpy(out, MAGIC, 4);
  out[4] = 2;
  memcpy(out + 5, to.hint, 4);
  memcpy(out + 9, epk, 32);

  int sl = 0;
  memcpy(sSigned + sl, DOMAIN_L, 15), sl += 15;
  memcpy(sSigned + sl, me.pk, 32), sl += 32;
  memcpy(sSigned + sl, to.pk, 32), sl += 32;
  memcpy(sSigned + sl, bind, bl), sl += bl;
  memcpy(sSigned + sl, out, 41), sl += 41;
  memcpy(sSigned + sl, head, hl), sl += hl;
  uint8_t sig[64];
  crypto_sign_detached(sig, nullptr, sSigned, sl, me.sk);

  memcpy(sInner, head, hl);
  memcpy(sInner + hl, sig, 64);
  int il = hl + 64;
  uint8_t nonce[24];
  boxNonce(epk, to.xpk, nonce);
  put16(out + 41, (uint16_t)(16 + il));
  if (crypto_box_easy(out + 43, sInner, il, nonce, to.xpk, esk) != 0) return -1;
  sodium_memzero(esk, sizeof(esk));
  sodium_memzero(h64, sizeof(h64));
  return 43 + 16 + il;
}

const char* codeName(int code) {
  static const char* names[] = {"ok",
                                "carry_bad_magic",
                                "carry_unknown_mode",
                                "carry_mode_refused",
                                "carry_bad_length",
                                "carry_not_for_me",
                                "carry_open_failed",
                                "carry_unknown_kind",
                                "carry_reserved_flags",
                                "carry_unknown_sender",
                                "carry_session_unknown",
                                "carry_bad_signature",
                                "carry_bad_content"};
  return code >= 0 && code <= BAD_CONTENT ? names[code] : "?";
}

// Checks 1-7 of A9: magic, mode, length, for me, the box, length, kind, flags.
static int openSealed(const Keys& me, const uint8_t* env, int len, Opened* o) {
  if (len < 5 || memcmp(env, MAGIC, 4) != 0) return BAD_MAGIC;
  if (env[4] != 1 && env[4] != 2) return UNKNOWN_MODE;
  if (env[4] == 1) return MODE_REFUSED;
  if (len < 43) return BAD_LENGTH;
  int m = get16(env + 41);
  if (len != 43 + m || m < 104) return BAD_LENGTH;
  if (memcmp(env + 5, me.hint, 4) != 0) return NOT_FOR_ME;
  if (m - 16 > (int)sizeof(o->inner)) return BAD_LENGTH;  // larger than this device takes
  const uint8_t* epk = env + 9;
  uint8_t shared[32];
  if (crypto_scalarmult(shared, me.xsk, epk) != 0) return OPEN_FAILED;  // an all-zero shared secret
  sodium_memzero(shared, sizeof(shared));
  uint8_t nonce[24];
  boxNonce(epk, me.xpk, nonce);
  if (crypto_box_open_easy(o->inner, env + 43, m, nonce, epk, me.xsk) != 0) return OPEN_FAILED;
  int il = m - 16;
  o->n = get16(o->inner + 22);
  if (o->n > 65431 || il != 24 + o->n + 64) return BAD_LENGTH;
  o->kind = o->inner[0];
  o->flags = o->inner[1];
  if (o->kind < MESSAGE || o->kind > CLOSE) return UNKNOWN_KIND;
  if ((o->flags & ~FLAG_BOUND) || ((o->flags & FLAG_BOUND) && o->kind != MESSAGE)) return RESERVED_FLAGS;
  memcpy(o->senderHint, o->inner + 2, 4);
  memcpy(o->session, o->inner + 6, 8);
  o->counter = get32(o->inner + 14);
  o->deadline = get32(o->inner + 18);
  return OK;
}

// Check 10: strict Ed25519 over DOMAIN || sender_pk || my_pk || bind || env[0:41] || inner_head.
static bool verify(const Opened& o, const uint8_t* env, const Peer& from, const Keys& me, const uint8_t* bindNonce);

// Check 11, carry.py 237-258.
static bool contentOk(const Opened& o) {
  const uint8_t* c = o.content();
  switch (o.kind) {
    case MESSAGE:
      return o.counter >= 1;
    case RECEIPT:
      return o.n == 45 && !o.counter && !o.deadline && (c[0] == 1 || c[0] == 2) && !memcmp(c + 1, o.session, 8);
    case CHALLENGE:
    case OPEN:
      return o.n == 16 && !o.counter && !o.deadline;
    case ASK:
    case CLOSE:
      return !o.n && !o.counter && !o.deadline;
  }
  return false;
}

int read(const Keys& me, const Peer* known, int nKnown, BindingFn binding, void* ctx, const uint8_t* env, int len,
         Opened* o, int* sender) {
  int r = openSealed(me, env, len, o);
  if (r != OK) return r;
  int cand[4], nc = 0;
  for (int i = 0; i < nKnown && nc < 4; i++)
    if (memcmp(known[i].hint, o->senderHint, 4) == 0) cand[nc++] = i;
  if (!nc) return UNKNOWN_SENDER;
  const uint8_t* bind[4] = {nullptr, nullptr, nullptr, nullptr};
  if (o->flags & FLAG_BOUND) {
    int withBinding = 0;
    for (int k = 0; k < nc; k++) {
      bind[k] = binding ? binding(cand[k], o->session, ctx) : nullptr;
      if (bind[k]) withBinding++;
    }
    if (!withBinding) return SESSION_UNKNOWN;
  }
  for (int k = 0; k < nc; k++) {
    if ((o->flags & FLAG_BOUND) && !bind[k]) continue;
    if (verify(*o, env, known[cand[k]], me, bind[k])) {
      if (!contentOk(*o)) return BAD_CONTENT;
      *sender = cand[k];
      return OK;
    }
  }
  return BAD_SIGNATURE;
}

static bool verify(const Opened& o, const uint8_t* env, const Peer& from, const Keys& me, const uint8_t* bindNonce) {
  uint8_t bind[17];
  int bl = bindBytes(bindNonce, bind);
  int hl = 24 + o.n, sl = 0;
  memcpy(sSigned + sl, DOMAIN_L, 15), sl += 15;
  memcpy(sSigned + sl, from.pk, 32), sl += 32;
  memcpy(sSigned + sl, me.pk, 32), sl += 32;
  memcpy(sSigned + sl, bind, bl), sl += bl;
  memcpy(sSigned + sl, env, 41), sl += 41;
  memcpy(sSigned + sl, o.inner, hl), sl += hl;
  return crypto_sign_verify_detached(o.inner + hl, sSigned, sl, from.pk) == 0;
}

// ---------------------------------------------------------------- frames

int split(const uint8_t* env, int len, uint8_t frames[][FRAME_MAX], int* lens, int maxFrames, int limit) {
  if (limit < HEADER + 1) return -2;  // frame_too_small
  const int part = limit - HEADER;
  int count = (len + part - 1) / part;
  if (count < 1 || count > 255) return -1;  // carry_too_large
  if (limit > FRAME_MAX || count > maxFrames) return -1;  // more than this device's buffers hold
  uint8_t h[32];
  sha256(env, len, h);
  for (int i = 0; i < count; i++) {
    uint8_t* f = frames[i];
    f[0] = 'A';
    f[1] = 'F';
    f[2] = 0;
    memcpy(f + 3, h, 4);
    f[7] = (uint8_t)i;
    f[8] = (uint8_t)count;
    int pl = len - i * part < part ? len - i * part : part;
    memcpy(f + HEADER, env + i * part, pl);
    lens[i] = HEADER + pl;
  }
  return count;
}

const char* frameErrorName(int e) {
  switch (e) {
    case FRAME_BAD_LENGTH: return "frame_bad_length";
    case FRAME_BAD_MAGIC: return "frame_bad_magic";
    case FRAME_UNKNOWN_SCHEME: return "frame_unknown_scheme";
    case FRAME_BAD_INDEX: return "frame_bad_index";
    case FRAME_COUNT_MISMATCH: return "frame_count_mismatch";
    case FRAME_CONFLICT: return "frame_conflict";
    case FRAME_TAG_MISMATCH: return "frame_tag_mismatch";
    case FRAME_TOO_MANY: return "frame_too_many_for_this_device";
  }
  return "?";
}

void Reassembly::clear() { memset(g_, 0, sizeof(g_)); }

// A message goes again whole, and what one try lacks is filled in from the next. So an incomplete envelope is kept
// until the sender has had three of its longest waits to send it again, and the last try has had its time on the
// medium: max(120, 2 n t, 3 * 2 t (n + a) * 1.5 + n t) seconds from the first frame. This is the rule the other
// runtimes keep (A10 in contract 3). n is the frame count the header gives, t the seconds a full frame takes at the
// pace of what comes in, and a the frames an answer of 200 bytes takes. 2 and 1.5 are the slack and the largest
// random addition in a sender's wait. Before 11 December 2026 it was max(120, 2 n * 17): over LoRa a third try at
// eight frames came after the group was gone.
uint32_t Reassembly::holdSeconds(int count) const {
  const int part = limit_ - HEADER;
  const int answer = (200 + part - 1) / part;
  const double turn = 2.0 * frameSeconds_ * (count + answer) * 1.5;  // the longest a sender waits between two tries
  double hold = 3.0 * turn + count * frameSeconds_;
  if (hold < 2.0 * count * frameSeconds_) hold = 2.0 * count * frameSeconds_;
  if (hold < 120.0) hold = 120.0;
  return (uint32_t)hold;
}

int Reassembly::add(const uint8_t* frame, int len, uint32_t now, uint8_t* out, int cap) {
  for (Group& g : g_)
    if (g.used && now - g.first > holdSeconds(g.count)) g.used = false;
  if (len < 10 || len > limit_) return FRAME_BAD_LENGTH;
  if (frame[0] != 'A' || frame[1] != 'F') return FRAME_BAD_MAGIC;
  if (frame[2] != 0) return FRAME_UNKNOWN_SCHEME;
  uint8_t idx = frame[7], count = frame[8];
  if (count < 1 || idx >= count) return FRAME_BAD_INDEX;
  if (count > MAX_FRAMES) return FRAME_TOO_MANY;
  Group* g = nullptr;
  for (Group& x : g_)
    if (x.used && memcmp(x.tag, frame + 3, 4) == 0) g = &x;
  if (!g) {
    for (Group& x : g_)
      if (!x.used) {
        g = &x;
        break;
      }
    if (!g) {  // evict the oldest
      g = &g_[0];
      for (Group& x : g_)
        if (x.first < g->first) g = &x;
    }
    memset(g, 0, sizeof(*g));
    g->used = true;
    memcpy(g->tag, frame + 3, 4);
    g->count = count;
    g->first = now;
  }
  if (g->count != count) {
    g->used = false;
    return FRAME_COUNT_MISMATCH;
  }
  int pl = len - HEADER;
  if (g->lens[idx]) {
    if (g->lens[idx] == pl && memcmp(g->parts[idx], frame + HEADER, pl) == 0) return 0;  // a copy
    g->used = false;
    return FRAME_CONFLICT;
  }
  g->lens[idx] = (uint8_t)pl;
  memcpy(g->parts[idx], frame + HEADER, pl);
  if (++g->have < g->count) return 0;
  int total = 0;
  for (int i = 0; i < g->count; i++) {
    if (total + g->lens[i] > cap) {
      g->used = false;
      return FRAME_TOO_MANY;
    }
    memcpy(out + total, g->parts[i], g->lens[i]);
    total += g->lens[i];
  }
  g->used = false;
  uint8_t h[32];
  sha256(out, total, h);
  if (memcmp(h, frame + 3, 4) != 0) return FRAME_TAG_MISMATCH;
  return total;
}

// ---------------------------------------------------------------- the session protocol

static uint8_t sEnv[MAX_ENV];
static Opened sOpened;

void Machine::begin(const Keys* me, const Peer* pc, const Hooks& hooks) {
  me_ = me;
  pc_ = pc;
  h_ = hooks;
  usedN_ = usedHead_ = 0;
  memset(waiting_, 0, sizeof(waiting_));
  memset(incoming_, 0, sizeof(incoming_));
  memset(asks_, 0, sizeof(asks_));
  askCount_ = 0;
  out_ = outBroken_ = receiptSeen_ = false;
  contentWaiting_ = false;
  pend_.active = false;
  qhead_ = qn_ = 0;
  srtt_ = 0;  // a new partner: its round trip is not known yet
  haveRtt_ = false;
  kept_ = 0;
}

void Machine::log(const char* fmt, ...) {
  if (!h_.log) return;
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  h_.log(buf);
}

static const char* kindName(uint8_t k) {
  static const char* names[] = {"?", "MESSAGE", "RECEIPT", "ASK", "CHALLENGE", "OPEN", "CLOSE"};
  return k <= 6 ? names[k] : "?";
}

void Machine::queue(const uint8_t* env, int len) {
  if (len <= 0) return;
  for (int i = 0; i < qn_; i++) {
    int k = (qhead_ + i) % QN;
    if (qlen_[k] == len && memcmp(q_[k], env, len) == 0) return;  // already waiting for the air
  }
  if (qn_ == QN) {
    log("queue full, dropped an envelope");
    return;
  }
  int k = (qhead_ + qn_) % QN;
  memcpy(q_[k], env, len);
  qlen_[k] = len;
  qn_++;
}

bool Machine::pop(uint8_t* env, int* len) {
  if (!qn_) return false;
  memcpy(env, q_[qhead_], qlen_[qhead_]);
  *len = qlen_[qhead_];
  qhead_ = (qhead_ + 1) % QN;
  qn_--;
  return true;
}

bool Machine::busy() const { return qn_ > 0 || pend_.active || contentWaiting_; }

int Machine::sealTo(uint8_t kind, uint8_t flags, const uint8_t S[8], uint32_t ctr, const uint8_t* c, int n,
                    const uint8_t* bind, const uint8_t* rnd, uint8_t* out) {
  return seal(*me_, *pc_, kind, flags, S, ctr, 0, c, n, bind, rnd, out, MAX_ENV);
}

// The round trip, smoothed as TCP does its SRTT: the first sample as it is, then 3/4 of the old and 1/4 of the new.
static double smoothRtt(double srtt, bool have, uint32_t sample) {
  return have ? 0.75 * srtt + 0.25 * (double)sample : (double)sample;
}

// The wait before a try goes again: turn's own time, or twice the smoothed round trip plus a second when that is
// longer, at most RTO_MAX. On Zigbee the round trip measures 0-1 s and nothing changes; through a bridge onto LoRa it
// measured 5-30 s, and a first try again after 3 s only added to the load (24 November 2026).
static constexpr uint32_t RTO_MAX = 120;
static uint32_t rtoFrom(uint32_t t, bool have, double srtt) {
  if (!have) return t;
  double r = 2.0 * srtt + 1.0;
  uint32_t w = r > RTO_MAX ? RTO_MAX : (uint32_t)(r + 0.5);
  return w > t ? w : t;
}

// The medium's time for this envelope, or the round trip's: the first wait without a kept one.
uint32_t Machine::baseTurn(int envLen) {
  int frames = (envLen + framePart_ - 1) / framePart_;
  double u = (rand() % 1000) / 1000.0;
  uint32_t t = (uint32_t)(2.0 * frameSeconds_ * (frames + 2) * (1.0 + 0.5 * u));
  return rtoFrom(t < 3 ? 3 : t, haveRtt_, srtt_);
}

uint32_t Machine::turn(int envLen) {
  uint32_t w = baseTurn(envLen);
  return kept_ > w ? kept_ : w;
}

void Machine::rttSample(uint32_t seconds) {
  srtt_ = smoothRtt(srtt_, haveRtt_, seconds);
  haveRtt_ = true;
  kept_ = 0;  // measured: the round trip decides again
  log("round trip %u s, smoothed %u.%u s", (unsigned)seconds, (unsigned)srtt_, (unsigned)(srtt_ * 10) % 10);
}

// An answer to something sent more than once gives no round trip: it may be to any of the sends (Karn's rule). As TCP
// does, the wait that got the answer is kept as the first wait until a round trip is measured. Without it, a side that
// goes again on a fast medium before the answer comes over a slow one never measures one: C6-4 on Zigbee sent its
// challenge again after 2.5 s, the open came over LoRa after 4 s, and it went on asking after 3 s (24 November 2026).
void Machine::keepWait(uint32_t w) {
  if (w > RTO_MAX) w = RTO_MAX;
  if (w <= kept_) return;
  kept_ = w;
  log("answer after a try again: first wait now %u s", (unsigned)w);
}

// The partner opened one of the sessions it asked for. It asked more than once only because our challenge was slow to
// come, so the other challenges need not go again (over LoRa they went on after the answer had come, 24 November 2026).
// They stay readable until WINDOW, so a late open in one of them is still taken.
void Machine::quietOthers(const Waiting* open) {
  int n = 0;
  for (Waiting& x : waiting_)
    if (&x != open && x.active && !x.used && !x.quiet) {
      x.quiet = true;
      n++;
    }
  if (n) log("%d other challenge%s not sent again", n, n == 1 ? "" : "s");
}

// The wait after the tries-th send of the same thing with no answer: the first wait t, doubled for every try after the
// first, up to BACKOFF_SPAN times the base wait (the medium's or the round trip's, without a kept wait) and at most
// BACKOFF_MAX seconds. With a fixed wait, a place on Zigbee asked every 3 s through a bridge onto LoRa, where one round
// takes 5-10 s; the asks and challenges from both ends filled the channel and an answer had not come after 218 s
// (24 November 2026). Doubling without a bound that follows the round trip waited 10, 20 and 40 s in a Zigbee mesh where
// a round takes 1 s and frames are lost at random, and a route mended after a relay was pulled was tried again only
// after 65 s (25 November 2026). A wait never ends up shorter than t: over sound one try takes longer than BACKOFF_MAX.
static constexpr uint32_t BACKOFF_MAX = 60, BACKOFF_SPAN = 4;
static uint32_t backoff(uint32_t t, int tries, uint32_t base) {
  uint32_t top = base * BACKOFF_SPAN < BACKOFF_MAX ? base * BACKOFF_SPAN : BACKOFF_MAX;
  uint32_t w = t;
  for (int i = 1; i < tries && w < top; i++) w *= 2;
  if (w > top) w = top;
  return w > t ? w : t;
}

// The wait before the tries-th send goes again.
uint32_t Machine::retryWait(int envLen, int tries) {
  uint32_t base = baseTurn(envLen);
  return backoff(kept_ > base ? kept_ : base, tries, base);
}

// An answer came after the tries-th send: the wait that got it, from the base wait, is kept (not from a wait already kept,
// or it grew with every lossy exchange: 24 then 48 s on the AtomS3, 25 November 2026).
void Machine::keepAfter(int envLen, int tries) {
  uint32_t base = baseTurn(envLen);
  keepWait(backoff(base, tries, base));
}

Machine::Waiting* Machine::findWaiting(const uint8_t S[8]) {
  for (Waiting& w : waiting_)
    if (w.active && memcmp(w.S, S, 8) == 0) return &w;
  return nullptr;
}

Machine::Incoming* Machine::findIncoming(const uint8_t S[8]) {
  for (Incoming& in : incoming_)
    if (in.active && memcmp(in.S, S, 8) == 0) return &in;
  return nullptr;
}

Machine::Incoming* Machine::openIncoming(const Waiting& w) {
  Incoming* slot = nullptr;
  for (Incoming& in : incoming_)
    if (!in.active) {
      slot = &in;
      break;
    }
  if (!slot) {
    slot = &incoming_[0];
    for (Incoming& in : incoming_)
      if (in.t0 < slot->t0) slot = &in;
  }
  memset(slot, 0, sizeof(*slot));
  slot->active = true;
  memcpy(slot->S, w.S, 8);
  memcpy(slot->N, w.N, 16);
  slot->t0 = w.t0;
  return slot;
}

const uint8_t* Machine::bindingFor(const uint8_t S[8], uint32_t now) {
  Incoming* in = findIncoming(S);
  if (in) return in->N;
  Waiting* w = findWaiting(S);
  if (w && !w->used && now - w->t0 <= WINDOW) return w->N;
  return nullptr;
}

struct BindCtx {
  Machine* m;
  uint32_t now;
};

static const uint8_t* machineBinding(int, const uint8_t session[8], void* ctx) {
  BindCtx* b = (BindCtx*)ctx;
  return b->m->bindingFor(session, b->now);
}

void Machine::receive(const uint8_t* env, int len, uint32_t now) {
  Opened& o = sOpened;
  BindCtx ctx = {this, now};
  int sender = -1;
  int r = read(*me_, pc_, 1, machineBinding, &ctx, env, len, &o, &sender);
  if (r == NOT_FOR_ME) return;  // for someone else in the room
  if (r != OK) {
    log("refused envelope: %s", codeName(r));
    return;
  }
  const uint8_t* c = o.content();
  switch (o.kind) {
    case MESSAGE:
      if (o.counter >= 1) onMessage(o, env, len, now);
      break;
    case RECEIPT:
      if (o.n == 45 && !o.counter && !o.deadline && (c[0] == 1 || c[0] == 2) && !memcmp(c + 1, o.session, 8))
        onReceipt(o, now);
      break;
    case ASK:
      if (!o.n && !o.counter && !o.deadline) onAsk(o, now);
      break;
    case CHALLENGE:
      if (o.n == 16 && !o.counter && !o.deadline) onChallenge(o, now);
      break;
    case OPEN:
      if (o.n == 16 && !o.counter && !o.deadline) onOpen(o, now);
      break;
    case CLOSE:
      if (!o.n && !o.counter && !o.deadline) {
        Incoming* in = findIncoming(o.session);
        if (in) in->active = false;
        if (out_ && !memcmp(outS_, o.session, 8)) outBroken_ = true;
        log("CLOSE");
      }
      break;
  }
}

// ---- as challenger: the PC sends to us

void Machine::onAsk(const Opened& o, uint32_t now) {
  for (int i = 0; i < usedN_; i++)
    if (memcmp(used_[i], o.session, 8) == 0) {
      log("ASK for a session already seen, ignored");
      return;
    }
  memcpy(used_[usedHead_], o.session, 8);
  usedHead_ = (usedHead_ + 1) % 32;
  if (usedN_ < 32) usedN_++;

  // The partner asks for a new session while the one it opened to us is young enough that it would still use it: it has
  // most likely restarted (sessions live in RAM), so it has forgotten ours to it as well. Our next message goes in a new
  // session at once. Before, an answer went three times into the forgotten session (refused there as
  // carry_session_unknown, which carry v1 cannot tell the sender) before a new one was asked for: about 80 s over LoRa
  // after the Cardputer had restarted (25 November 2026).
  for (const Incoming& in : incoming_)
    if (in.active && now - in.t0 < LIFETIME - WINDOW - 60) {
      partnerRestarted(now);
      break;
    }

  uint8_t rnd32[32], h64[64], cnt[8];
  h_.random(RND_CHALLENGE, rnd32, 32);
  uint64_t count = h_.nextCount();
  for (int i = 0; i < 8; i++) cnt[i] = (uint8_t)(count >> (56 - 8 * i));
  crypto_hash_sha512_state st;
  crypto_hash_sha512_init(&st);
  crypto_hash_sha512_update(&st, (const uint8_t*)CHALLENGE_L, 25);
  crypto_hash_sha512_update(&st, me_->seed, 32);
  crypto_hash_sha512_update(&st, rnd32, 32);
  crypto_hash_sha512_update(&st, pc_->pk, 32);
  crypto_hash_sha512_update(&st, o.session, 8);
  crypto_hash_sha512_update(&st, cnt, 8);
  crypto_hash_sha512_final(&st, h64);

  Waiting* w = nullptr;
  for (Waiting& x : waiting_)
    if (!x.active) {
      w = &x;
      break;
    }
  if (!w) {
    w = &waiting_[0];
    for (Waiting& x : waiting_)
      if (x.t0 < w->t0) w = &x;
  }
  memset(w, 0, sizeof(*w));
  w->active = true;
  memcpy(w->S, o.session, 8);
  memcpy(w->N, h64, 16);
  w->t0 = now;
  uint8_t srnd[32];
  h_.random(RND_SEAL, srnd, 32);
  w->len = sealTo(CHALLENGE, 0, w->S, 0, w->N, 16, nullptr, srnd, w->env);
  queue(w->env, w->len);
  w->tries = 1;
  w->next = now + turn(w->len);
  log("ASK -> CHALLENGE");
}

void Machine::onOpen(const Opened& o, uint32_t now) {
  Waiting* w = findWaiting(o.session);
  if (!w || memcmp(w->N, o.content(), 16) != 0 || w->used || now - w->t0 > WINDOW) return;
  if (w->tries == 1)
    rttSample(now - w->t0);
  else
    keepAfter(w->len, w->tries);  // a challenge sent more than once could be answered for any of its tries
  openIncoming(*w);
  w->used = true;
  log("OPEN: session open");
  quietOthers(w);
}

void Machine::onMessage(const Opened& o, const uint8_t* env, int len, uint32_t now) {
  uint8_t h[32];
  sha256(env, len, h);
  Incoming* in = findIncoming(o.session);
  if (!in) {
    Waiting* w = findWaiting(o.session);
    if (!w || w->used || now - w->t0 > WINDOW) return;
    in = openIncoming(*w);
    w->used = true;
    log("MESSAGE opened the session (OPEN was lost)");
    quietOthers(w);
  }
  for (int k = 0; k < in->nm; k++) {
    if (in->marks[k].ctr == o.counter) {
      if (memcmp(in->marks[k].h, h, 32) == 0) {
        log("copy of MESSAGE %u, same receipt again", (unsigned)o.counter);
        sendReceipt(o.session, o.counter, h);
      }
      return;
    }
  }
  if (now - in->t0 > LIFETIME) return;
  if (in->highest >= 64 && o.counter <= in->highest - 64) return;
  if (in->nm == 16) {
    memmove(&in->marks[0], &in->marks[1], 15 * sizeof(in->marks[0]));
    in->nm = 15;
  }
  in->marks[in->nm].ctr = o.counter;
  memcpy(in->marks[in->nm].h, h, 32);
  in->nm++;
  if (o.counter > in->highest) in->highest = o.counter;
  log("MESSAGE %u accepted (%u bytes)", (unsigned)o.counter, (unsigned)o.n);
  if (h_.message) h_.message(o.content(), o.n);
  sendReceipt(o.session, o.counter, h);
}

void Machine::sendReceipt(const uint8_t S[8], uint32_t ctr, const uint8_t h[32]) {
  uint8_t body[45], rnd[32];
  body[0] = 1;  // STORED
  memcpy(body + 1, S, 8);
  put32(body + 9, ctr);
  memcpy(body + 13, h, 32);
  crypto_hash_sha256_state st;
  crypto_hash_sha256_init(&st);
  crypto_hash_sha256_update(&st, (const uint8_t*)RECEIPT_L, 23);
  crypto_hash_sha256_update(&st, h, 32);
  crypto_hash_sha256_final(&st, rnd);
  int l = sealTo(RECEIPT, 0, S, 0, body, 45, nullptr, rnd, sEnv);
  queue(sEnv, l);
}

// ---- as initiator: we send to the PC

bool Machine::sessionUsable(uint32_t now) const {
  return out_ && !outBroken_ && now - answeredAt_ < LIFETIME - WINDOW;
}

bool Machine::send(const uint8_t* content, int n, uint32_t now) {
  if (contentWaiting_ || pend_.active || n < 0 || n > MAX_CONTENT) return false;
  memcpy(content_, content, n);
  contentLen_ = n;
  contentWaiting_ = true;
  renewTried_ = false;
  if (sessionUsable(now)) {
    reusedSession_ = true;
    sendPendingContent(now);
  } else {
    reusedSession_ = false;
    askCount_ = 0;
    startAsk(now);
  }
  return true;
}

void Machine::startAsk(uint32_t now) {
  Ask* a = nullptr;
  for (Ask& x : asks_)
    if (!x.active) {
      a = &x;
      break;
    }
  if (!a) {
    a = &asks_[0];
    for (Ask& x : asks_)
      if (x.at < a->at) a = &x;
  }
  a->active = true;
  h_.random(RND_SESSION, a->S, 8);
  a->at = now;
  uint8_t rnd[32];
  h_.random(RND_SEAL, rnd, 32);
  int l = sealTo(ASK, 0, a->S, 0, nullptr, 0, nullptr, rnd, sEnv);
  queue(sEnv, l);
  askCount_++;
  nextAsk_ = now + retryWait(l, askCount_);
  log("ASK %d", askCount_);
}

void Machine::onChallenge(const Opened& o, uint32_t now) {
  if (out_ && memcmp(outS_, o.session, 8) == 0) return;  // already answered
  Ask* a = nullptr;
  for (Ask& x : asks_)
    if (x.active && memcmp(x.S, o.session, 8) == 0) a = &x;
  if (!a || now - a->at > WINDOW) {
    log("unexpected CHALLENGE, ignored");
    return;
  }
  rttSample(now - a->at);  // each ask has its own session, so this answer is to that one ask
  out_ = true;
  outBroken_ = false;
  receiptSeen_ = false;
  memcpy(outS_, o.session, 8);
  memcpy(outN_, o.content(), 16);
  answeredAt_ = now;
  counter_ = 0;
  for (Ask& x : asks_) x.active = false;
  uint8_t rnd[32];
  h_.random(RND_SEAL, rnd, 32);
  openLen_ = sealTo(OPEN, 0, outS_, 0, outN_, 16, nullptr, rnd, openEnv_);
  queue(openEnv_, openLen_);
  openTries_ = 1;
  openNext_ = now + turn(openLen_);
  log("CHALLENGE -> OPEN");
  if (contentWaiting_) sendPendingContent(now);
}

void Machine::sendPendingContent(uint32_t now) {
  counter_++;
  uint8_t rnd[32];
  h_.random(RND_SEAL, rnd, 32);
  pend_.len = sealTo(MESSAGE, FLAG_BOUND, outS_, counter_, content_, contentLen_, outN_, rnd, pend_.env);
  if (pend_.len < 0) {
    contentWaiting_ = false;
    if (h_.sent) h_.sent(counter_, false);
    return;
  }
  pend_.active = true;
  memcpy(pend_.S, outS_, 8);
  pend_.ctr = counter_;
  sha256(pend_.env, pend_.len, pend_.h);
  pend_.tries = 1;
  pend_.sent0 = now;
  pend_.next = now + turn(pend_.len);
  queue(pend_.env, pend_.len);
  contentWaiting_ = false;
  log("MESSAGE %u sealed (%d bytes)", (unsigned)counter_, pend_.len);
}

void Machine::onReceipt(const Opened& o, uint32_t now) {
  (void)now;
  const uint8_t* b = o.content();
  if (!pend_.active || memcmp(b + 1, pend_.S, 8) != 0 || get32(b + 9) != pend_.ctr || memcmp(b + 13, pend_.h, 32) != 0) {
    log("RECEIPT for nothing pending, ignored");
    return;
  }
  pend_.active = false;
  if (pend_.tries == 1)
    rttSample(now - pend_.sent0);  // sent once: the receipt is to that send
  else
    keepAfter(pend_.len, pend_.tries);
  if (out_ && memcmp(pend_.S, outS_, 8) == 0) receiptSeen_ = true;
  log("RECEIPT: message %u confirmed", (unsigned)pend_.ctr);
  if (h_.sent) h_.sent(pend_.ctr, true);
}

void Machine::partnerRestarted(uint32_t now) {
  if (!out_) return;  // no session of ours to it: nothing to forget
  out_ = outBroken_ = receiptSeen_ = false;
  if (pend_.active) {  // a message waits for its receipt in the old session: it goes again in a new one
    pend_.active = false;
    contentWaiting_ = true;
    reusedSession_ = false;
    askCount_ = 0;
    startAsk(now);
    log("partner asked anew: message %u goes again in a new session", (unsigned)pend_.ctr);
  } else {
    log("partner asked anew: our next message goes in a new session");
  }
}

void Machine::resetOutgoing(uint32_t now) {
  bool hadPending = pend_.active;
  uint32_t ctr = pend_.ctr;
  out_ = outBroken_ = receiptSeen_ = false;
  for (Ask& x : asks_) x.active = false;
  qhead_ = qn_ = 0;
  if (pend_.active) {  // content_ still holds what it carried
    pend_.active = false;
    contentWaiting_ = true;
  }
  if (contentWaiting_) {
    askCount_ = 0;
    startAsk(now);
  }
  if (hadPending) log("link back: message %u goes again in a new session", (unsigned)ctr);
}

void Machine::tick(uint32_t now) {
  for (Waiting& w : waiting_) {
    if (!w.active) continue;
    if (now - w.t0 > WINDOW) {
      w.active = false;
      continue;
    }
    if (!w.used && !w.quiet && w.tries < 3 && (int32_t)(now - w.next) >= 0 && now - w.t0 <= WINDOW - 68) {
      queue(w.env, w.len);
      w.tries++;
      w.next = now + retryWait(w.len, w.tries);
      log("CHALLENGE again");
    }
  }
  for (Incoming& in : incoming_)
    if (in.active && now - in.t0 > LIFETIME) in.active = false;

  if (contentWaiting_ && !sessionUsable(now) && (int32_t)(now - nextAsk_) >= 0) {
    if (askCount_ < 10) {
      startAsk(now);
    } else {
      contentWaiting_ = false;
      for (Ask& x : asks_) x.active = false;
      log("no CHALLENGE after %d asks, message not sent", askCount_);
      if (h_.sent) h_.sent(0, false);
    }
  }
  if (out_ && !receiptSeen_ && openTries_ < 3 && (int32_t)(now - openNext_) >= 0 && now - answeredAt_ <= WINDOW - 68) {
    queue(openEnv_, openLen_);
    openTries_++;
    openNext_ = now + retryWait(openLen_, openTries_);
    log("OPEN again");
  }
  if (pend_.active && (int32_t)(now - pend_.next) >= 0) {
    if (pend_.tries >= 3 && reusedSession_ && !renewTried_) {
      // No receipt after 3 tries in a session opened before this message: the other side may have restarted and
      // forgotten it (aamio's runtime keeps no sessions over a restart). Ask for a new session, once, and send there.
      renewTried_ = true;
      reusedSession_ = false;
      log("MESSAGE %u: no receipt in an older session, asking for a new one", (unsigned)pend_.ctr);
      resetOutgoing(now);
      return;
    }
    if (pend_.tries < 10) {
      queue(pend_.env, pend_.len);
      pend_.tries++;
      pend_.next = now + retryWait(pend_.len, pend_.tries);
      if (pend_.tries > 3 && !receiptSeen_) outBroken_ = true;
      log("MESSAGE %u again (try %d)", (unsigned)pend_.ctr, pend_.tries);
    } else {
      pend_.active = false;
      log("MESSAGE %u: no receipt after %d tries", (unsigned)pend_.ctr, pend_.tries);
      if (h_.sent) h_.sent(pend_.ctr, false);
    }
  }
}

}  // namespace carry

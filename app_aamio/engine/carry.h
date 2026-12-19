// aamio-carry-v1 for the Atom Echo: envelopes, frames and the session protocol, as aamio-python 0.7.0
// speaks them over earshot-link (see docs/earshot-link-spec.md). One partner: the PC.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace carry {

enum Kind : uint8_t { MESSAGE = 1, RECEIPT = 2, ASK = 3, CHALLENGE = 4, OPEN = 5, CLOSE = 6 };
constexpr uint8_t FLAG_BOUND = 0x01;
constexpr int FRAME_LIMIT = 128, HEADER = 9, PART = FRAME_LIMIT - HEADER;  // 119: sound and Bluetooth
// LoRa carries up to 255 bytes a packet: a challenge, an open, a receipt or a short message is one frame there.
constexpr int FRAME_MAX = 255, PART_MAX = FRAME_MAX - HEADER;  // 246
constexpr int MAX_CONTENT = 800;
constexpr int MAX_ENV = 147 + MAX_CONTENT;
constexpr int MAX_FRAMES = (MAX_ENV + PART - 1) / PART;  // 8
constexpr uint32_t WINDOW = 480, LIFETIME = 3600;         // the "sound" profile

// ---------------------------------------------------------------- keys and envelopes

struct Keys {
  uint8_t seed[32], pk[32], sk[64], xsk[32], xpk[32], hint[4];
};
struct Peer {
  uint8_t pk[32], xpk[32], hint[4];
};

bool init();  // sodium_init
bool keysFromSeed(const uint8_t seed[32], Keys* k);
bool peerFromPk(const uint8_t pk[32], Peer* p);
void sha256(const uint8_t* d, size_t n, uint8_t out[32]);
int base64url(const uint8_t* d, int n, char* out);           // no padding; returns length
int unbase64url(const char* s, uint8_t* out, int cap);        // returns bytes, or -1

// Seal an envelope (A3/A4). bindNonce: 16 bytes for a BOUND message, else nullptr. deadline 0 is none.
// Returns the length, or -1 (carry_too_large, or no room in out).
int seal(const Keys& me, const Peer& to, uint8_t kind, uint8_t flags, const uint8_t session[8], uint32_t counter,
         uint32_t deadline, const uint8_t* content, int n, const uint8_t* bindNonce, const uint8_t rnd[32], uint8_t* out,
         int cap);

struct Opened {
  uint8_t kind, flags, senderHint[4], session[8];
  uint32_t counter, deadline;
  uint16_t n;
  uint8_t inner[24 + MAX_CONTENT + 64];
  const uint8_t* content() const { return inner + 24; }
};

// The A9 checks in their order; read() returns the code of the first that fails.
enum Code : int {
  OK = 0,
  BAD_MAGIC,       // carry_bad_magic
  UNKNOWN_MODE,    // carry_unknown_mode
  MODE_REFUSED,    // carry_mode_refused: readable; the sound profile is sealed only
  BAD_LENGTH,      // carry_bad_length
  NOT_FOR_ME,      // carry_not_for_me
  OPEN_FAILED,     // carry_open_failed
  UNKNOWN_KIND,    // carry_unknown_kind
  RESERVED_FLAGS,  // carry_reserved_flags
  UNKNOWN_SENDER,  // carry_unknown_sender
  SESSION_UNKNOWN, // carry_session_unknown
  BAD_SIGNATURE,   // carry_bad_signature
  BAD_CONTENT,     // carry_bad_content
};
const char* codeName(int code);

// The binding (16-byte challenge nonce) for a BOUND message from known[peer] in session, or nullptr.
typedef const uint8_t* (*BindingFn)(int peer, const uint8_t session[8], void* ctx);

// Reads a sealed envelope as carry.read does: magic, mode, length, for me, open, length, kind, flags, the
// sender among up to 4 known keys that share its hint (address-book order), the binding, a strict Ed25519
// signature, and the content rules. Returns OK with *o filled and *sender = index into known, or a Code.
int read(const Keys& me, const Peer* known, int nKnown, BindingFn binding, void* ctx, const uint8_t* env, int len,
         Opened* o, int* sender);

// ---------------------------------------------------------------- frames

// Split at `limit` bytes per frame (9-byte header + part). Returns the count, -1 for more than 255 frames
// or maxFrames (carry_too_large), -2 for a limit with no room for a part (frame_too_small).
int split(const uint8_t* env, int len, uint8_t frames[][FRAME_MAX], int* lens, int maxFrames, int limit = FRAME_LIMIT);

enum FrameError : int {
  FRAME_BAD_LENGTH = -1,
  FRAME_BAD_MAGIC = -2,
  FRAME_UNKNOWN_SCHEME = -3,
  FRAME_BAD_INDEX = -4,
  FRAME_COUNT_MISMATCH = -5,
  FRAME_CONFLICT = -6,
  FRAME_TAG_MISMATCH = -7,
  FRAME_TOO_MANY = -8,  // more frames than this device keeps for one envelope
};
const char* frameErrorName(int e);

class Reassembly {
 public:
  // A received frame. Returns the envelope length when one is complete (copied to out), 0 when more
  // frames are needed, or a FrameError when the frame (and with conflicts, its group) was dropped.
  int add(const uint8_t* frame, int len, uint32_t now, uint8_t* out, int cap);
  void clear();
  // The biggest frame taken: FRAME_LIMIT (sound, Bluetooth) unless a medium carries more (LoRa: FRAME_MAX).
  void setLimit(int limit) { limit_ = limit < FRAME_MAX ? limit : FRAME_MAX; }
  // The seconds a full frame takes at the pace of what comes in. Without it the pace is that of sound, the slowest
  // medium this code runs on.
  void setFrameSeconds(double s) { frameSeconds_ = s; }
  // How long an incomplete envelope of count frames is kept after its first frame, in seconds.
  uint32_t holdSeconds(int count) const;

 private:
  static constexpr int GROUPS = 4;
  struct Group {
    bool used;
    uint8_t tag[4], count, have;
    uint32_t first;
    uint8_t lens[MAX_FRAMES];
    uint8_t parts[MAX_FRAMES][PART_MAX];
  };
  Group g_[GROUPS] = {};
  int limit_ = FRAME_LIMIT;
  double frameSeconds_ = 16.98;
};

// ---------------------------------------------------------------- the session protocol

enum Rnd { RND_SEAL = 0, RND_CHALLENGE = 1, RND_SESSION = 2 };

struct Hooks {
  void (*random)(int purpose, uint8_t* out, size_t n);  // RND_SEAL/CHALLENGE: 32 bytes, RND_SESSION: 8
  uint64_t (*nextCount)();                              // persistent, never repeats (challenge nonces)
  void (*message)(const uint8_t* content, int n);       // a message from the PC was accepted
  void (*sent)(uint32_t counter, bool confirmed);       // our message: receipt came / gave up
  void (*log)(const char* text);
};

class Machine {
 public:
  void begin(const Keys* me, const Peer* pc, const Hooks& hooks);
  // How long one frame takes on the medium: sound 16.98 s (the default), Bluetooth a fraction of a second.
  // Retries wait 2 * frameSeconds * (frames + 2) * (1 + u/2), at least 3 s.
  void setFrameSeconds(double s) { frameSeconds_ = s; }
  // The frame size the envelopes are cut into on this link (retries are timed by the number of frames).
  void setFrameLimit(int limit) { framePart_ = (limit < FRAME_MAX ? limit : FRAME_MAX) - HEADER; }
  void receive(const uint8_t* env, int len, uint32_t now);  // a complete envelope from the air
  bool send(const uint8_t* content, int n, uint32_t now);   // false while another message is in flight
  void tick(uint32_t now);
  bool pop(uint8_t* env, int* len);  // the next envelope to play, oldest first
  bool busy() const;                 // anything queued or in flight
  int queued() const { return qn_; }
  const uint8_t* bindingFor(const uint8_t S[8], uint32_t now);  // the nonce a BOUND message in S is checked against
  // The link came (back), as a Bluetooth connection: the partner may have restarted and forgotten our session
  // (sessions live in RAM). Drop it and what is queued, and send a message still waiting for its receipt again
  // in a new session. Over Bluetooth a new handshake costs milliseconds.
  void resetOutgoing(uint32_t now);

 private:
  struct Waiting {  // we gave a challenge (PC is the initiator)
    bool active, used, quiet;  // quiet: another session from the partner opened, so this one is not sent again
    uint8_t S[8], N[16];
    uint32_t t0, next;
    uint8_t tries;
    uint8_t env[163];
    int len;
  };
  struct Incoming {  // open session the PC sends in
    bool active;
    uint8_t S[8], N[16];
    uint32_t t0, highest;
    struct {
      uint32_t ctr;
      uint8_t h[32];
    } marks[16];
    uint8_t nm;
  };
  struct Ask {
    bool active;
    uint8_t S[8];
    uint32_t at;
  };

  void log(const char* fmt, ...);
  void queue(const uint8_t* env, int len);
  int sealTo(uint8_t kind, uint8_t flags, const uint8_t S[8], uint32_t ctr, const uint8_t* c, int n, const uint8_t* bind,
             const uint8_t* rnd, uint8_t* out);
  uint32_t baseTurn(int envLen);
  uint32_t turn(int envLen);
  uint32_t retryWait(int envLen, int tries);
  void keepAfter(int envLen, int tries);
  void rttSample(uint32_t seconds);
  void keepWait(uint32_t seconds);
  void partnerRestarted(uint32_t now);
  void quietOthers(const Waiting* open);
  void onAsk(const Opened& o, uint32_t now);
  void onOpen(const Opened& o, uint32_t now);
  void onMessage(const Opened& o, const uint8_t* env, int len, uint32_t now);
  void onChallenge(const Opened& o, uint32_t now);
  void onReceipt(const Opened& o, uint32_t now);
  void sendReceipt(const uint8_t S[8], uint32_t ctr, const uint8_t h[32]);
  void startAsk(uint32_t now);
  void sendPendingContent(uint32_t now);
  bool sessionUsable(uint32_t now) const;
  Waiting* findWaiting(const uint8_t S[8]);
  Incoming* findIncoming(const uint8_t S[8]);
  Incoming* openIncoming(const Waiting& w);

  const Keys* me_ = nullptr;
  const Peer* pc_ = nullptr;
  Hooks h_ = {};
  double frameSeconds_ = 16.98;
  int framePart_ = PART;
  // The round trip to this partner as measured (ASK to CHALLENGE, CHALLENGE to OPEN, MESSAGE to RECEIPT, each only
  // when it went once), smoothed. A bridge may put a slower medium between us than the one we send on.
  double srtt_ = 0;
  bool haveRtt_ = false;
  // The wait that got an answer to something sent more than once, kept as the first wait until a round trip is
  // measured (Karn's rule, as TCP keeps its backed-off timeout). 0: none.
  uint32_t kept_ = 0;

  // as challenger
  uint8_t used_[32][8];
  int usedN_ = 0, usedHead_ = 0;
  Waiting waiting_[4] = {};
  Incoming incoming_[4] = {};

  // as initiator
  Ask asks_[4] = {};
  int askCount_ = 0;
  uint32_t nextAsk_ = 0;
  bool out_ = false, outBroken_ = false, receiptSeen_ = false;
  uint8_t outS_[8], outN_[16];
  uint32_t answeredAt_ = 0, counter_ = 0;
  uint8_t openEnv_[163];
  int openLen_ = 0, openTries_ = 0;
  uint32_t openNext_ = 0;
  bool contentWaiting_ = false;
  // The message in flight went into a session opened before it (not one asked for it), and whether a new session was
  // already asked for it once because no receipt came: the other side may have restarted and forgotten the old one.
  bool reusedSession_ = false, renewTried_ = false;
  uint8_t content_[MAX_CONTENT];
  int contentLen_ = 0;
  struct {
    bool active;
    uint8_t S[8];
    uint32_t ctr;
    uint8_t env[MAX_ENV];
    int len;
    uint8_t h[32];
    int tries;
    uint32_t next, sent0;  // sent0: when it first went, for the round trip
  } pend_ = {};

  // envelopes waiting for the air
  static constexpr int QN = 6;
  uint8_t q_[QN][MAX_ENV];
  int qlen_[QN];
  int qhead_ = 0, qn_ = 0;
};

}  // namespace carry

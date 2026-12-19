// Port of aamio_earshot/codec.py (aisense-audio-v2). See earshot.h.
#include "earshot.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace earshot {

static const uint8_t PREAMBLE[32] = {0, 3, 0, 3, 1, 2, 1, 2, 3, 1, 0, 2, 0, 1, 3, 2,
                                     1, 0, 2, 3, 2, 0, 3, 1, 3, 2, 0, 1, 2, 1, 3, 0};
static const uint8_t MARKER[8] = {3, 0, 2, 0, 1, 3, 1, 2};
static const uint16_t SETS[3][3][4] = {
    {{800, 1400, 2200, 3000}, {1000, 1800, 2400, 2800}, {1200, 1600, 2000, 2600}},
    {{14000, 14600, 15200, 15800}, {14200, 14800, 15400, 16000}, {14400, 15000, 15600, 16200}},
    {{18000, 18600, 19200, 19800}, {18200, 18800, 19400, 20000}, {18400, 19000, 19600, 20200}},
};
static constexpr int BLOCK = 16;
static constexpr int HEADER_PARITY = 8;
static constexpr uint8_t VERSION = 3;
static constexpr double WINDOW_START = 0.25;
static constexpr int DECIMATION = 16;
static constexpr int HOP = 4;
static constexpr float BB_SCALE = 1.0f / (16384.0f * 4096.0f);

static long phpRound(double x) { return x >= 0 ? (long)floor(x + 0.5) : -(long)floor(-x + 0.5); }

// ------------------------------------------------------------------ GF(256)

static uint8_t EXP[512], LOG[256];
static bool tablesReady = false;

static void tables() {
  if (tablesReady) return;
  int x = 1;
  for (int i = 0; i < 255; i++) {
    EXP[i] = (uint8_t)x;
    LOG[x] = (uint8_t)i;
    x <<= 1;
    if (x & 0x100) x ^= 0x11d;
  }
  for (int i = 255; i < 512; i++) EXP[i] = EXP[i - 255];
  tablesReady = true;
}

static inline uint8_t mul(uint8_t a, uint8_t b) { return (a && b) ? EXP[LOG[a] + LOG[b]] : 0; }

static inline uint8_t dv(uint8_t a, uint8_t b) {
  if (!a) return 0;
  return EXP[((LOG[a] - LOG[b]) % 255 + 255) % 255];
}

static uint8_t evalHigh(const uint8_t* p, int n, uint8_t x) {
  uint8_t y = p[0];
  for (int i = 1; i < n; i++) y = mul(y, x) ^ p[i];
  return y;
}

static uint8_t evalLow(const uint8_t* p, int n, uint8_t x) {
  uint8_t y = 0;
  for (int i = n - 1; i >= 0; i--) y = mul(y, x) ^ p[i];
  return y;
}

static int generator(int nsym, uint8_t* g) {
  uint8_t r[80];
  int len = 1;
  g[0] = 1;
  for (int i = 0; i < nsym; i++) {
    memset(r, 0, len + 1);
    for (int k = 0; k < len; k++) {
      r[k] ^= g[k];
      r[k + 1] ^= mul(g[k], EXP[i]);
    }
    len++;
    memcpy(g, r, len);
  }
  return len;
}

int rsEncode(const uint8_t* msg, int len, int nsym, uint8_t* out) {
  tables();
  uint8_t g[80];
  int gl = generator(nsym, g);
  uint8_t work[MAX_PACKET + 48];
  memcpy(work, msg, len);
  memset(work + len, 0, nsym);
  for (int i = 0; i < len; i++) {
    uint8_t c = work[i];
    if (c)
      for (int j = 1; j < gl; j++) work[i + j] ^= mul(g[j], c);
  }
  memmove(out, msg, len);
  memcpy(out + len, work + len, nsym);
  return len + nsym;
}

int rsDecode(uint8_t* msg, int n, int nsym, const int* erasuresIn, int neIn) {
  tables();
  const int CAP = 192;
  int er[64];
  int ne = 0;
  for (int i = 0; i < neIn; i++) {
    bool dup = false;
    for (int j = 0; j < ne; j++)
      if (er[j] == erasuresIn[i]) dup = true;
    if (!dup) {
      if (ne >= 64) return -1;
      er[ne++] = erasuresIn[i];
    }
  }
  for (int i = 1; i < ne; i++) {
    int v = er[i], j = i - 1;
    while (j >= 0 && er[j] > v) {
      er[j + 1] = er[j];
      j--;
    }
    er[j + 1] = v;
  }
  if (ne > nsym || n <= nsym || nsym > 64) return -1;

  uint8_t s[64];
  bool any = false;
  for (int i = 0; i < nsym; i++) {
    s[i] = evalHigh(msg, n, EXP[i]);
    if (s[i]) any = true;
  }
  if (!any) return n - nsym;

  uint8_t lam[CAP], b[CAP], tmp[CAP], scaled[CAP];
  int lamLen = 1, bLen;
  lam[0] = 1;
  for (int e = 0; e < ne; e++) {
    uint8_t x = EXP[n - 1 - er[e]];
    memset(tmp, 0, lamLen + 1);
    for (int i = 0; i < lamLen; i++) {
      if (lam[i]) {
        tmp[i] ^= lam[i];
        tmp[i + 1] ^= mul(lam[i], x);
      }
    }
    lamLen++;
    memcpy(lam, tmp, lamLen);
  }
  memcpy(b, lam, lamLen);
  bLen = lamLen;
  int bigL = ne;

  for (int r = ne; r < nsym; r++) {
    uint8_t delta = 0;
    for (int j = 0; j < lamLen; j++)
      if (r - j >= 0) delta ^= mul(lam[j], s[r - j]);
    if (bLen + 1 >= CAP) return -1;
    memmove(b + 1, b, bLen);
    b[0] = 0;
    bLen++;
    if (delta) {
      for (int i = 0; i < bLen; i++) scaled[i] = mul(delta, b[i]);
      int newLen = lamLen > bLen ? lamLen : bLen;
      for (int i = 0; i < newLen; i++) tmp[i] = (i < lamLen ? lam[i] : 0) ^ (i < bLen ? scaled[i] : 0);
      if (2 * bigL <= r + ne) {
        for (int i = 0; i < lamLen; i++) b[i] = dv(lam[i], delta);
        bLen = lamLen;
        bigL = r + 1 + ne - bigL;
      }
      memcpy(lam, tmp, newLen);
      lamLen = newLen;
    }
  }
  while (lamLen > 1 && lam[lamLen - 1] == 0) lamLen--;
  int errs = lamLen - 1;
  if (2 * (errs - ne) + ne > nsym) return -1;

  int pos[CAP];
  int np = 0;
  for (int p = 0; p < n; p++) {
    if (evalLow(lam, lamLen, EXP[(255 - (n - 1 - p)) % 255]) == 0) {
      if (np >= CAP) return -1;
      pos[np++] = p;
    }
  }
  if (np != errs) return -1;

  uint8_t omega[64];
  memset(omega, 0, nsym);
  for (int i = 0; i < nsym; i++)
    if (s[i])
      for (int j = 0; j < lamLen && i + j < nsym; j++) omega[i + j] ^= mul(s[i], lam[j]);

  uint8_t dlam[CAP];
  int dl = lamLen - 1;
  for (int i = 1; i < lamLen; i++) dlam[i - 1] = (i % 2 == 1) ? lam[i] : 0;

  for (int k = 0; k < np; k++) {
    int p = pos[k];
    uint8_t xk = EXP[n - 1 - p];
    uint8_t xinv = EXP[(255 - (n - 1 - p)) % 255];
    uint8_t den = dl > 0 ? evalLow(dlam, dl, xinv) : 0;
    if (!den) return -1;
    msg[p] ^= mul(xk, dv(evalLow(omega, nsym, xinv), den));
  }
  for (int i = 0; i < nsym; i++)
    if (evalHigh(msg, n, EXP[i])) return -1;
  return n - nsym;
}

// ------------------------------------------------------------------ packet

uint32_t crc32(const uint8_t* d, size_t n, uint32_t crc) {
  crc = ~crc;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

int bodyParity(int length) { return 16 + 2 * ((length + 4) / 16); }

int packetBytes(const uint8_t* payload, int len, uint8_t* out) {
  if (len < 1 || len > MAX_BYTES) return -1;
  uint8_t header[4] = {'A', 'S', VERSION, (uint8_t)len};
  int n = rsEncode(header, 4, HEADER_PARITY, out);
  uint8_t body[MAX_BYTES + 4];
  memcpy(body, payload, len);
  uint32_t c = crc32(payload, len, crc32(header, 4));
  body[len] = (uint8_t)(c >> 24);
  body[len + 1] = (uint8_t)(c >> 16);
  body[len + 2] = (uint8_t)(c >> 8);
  body[len + 3] = (uint8_t)c;
  n += rsEncode(body, len + 4, bodyParity(len), out + n);
  return n;
}

int symbols(const uint8_t* payload, int len, uint8_t* out) {
  uint8_t pkt[MAX_PACKET];
  int n = packetBytes(payload, len, pkt);
  if (n < 0) return -1;
  int k = 0;
  for (int i = 0; i < 32; i++) out[k++] = PREAMBLE[i];
  for (int i = 0; i < n; i++) {
    if (i % BLOCK == 0)
      for (int j = 0; j < 8; j++) out[k++] = MARKER[j];
    uint8_t b = pkt[i];
    out[k++] = (b >> 6) & 3;
    out[k++] = (b >> 4) & 3;
    out[k++] = (b >> 2) & 3;
    out[k++] = b & 3;
  }
  return k;
}

int toneFor(Mode mode, int position, int value) { return SETS[mode][position % 3][value]; }

// ------------------------------------------------------------------ synthesizer

void Synth::begin(Mode mode, float level) {
  mode_ = mode;
  level_ = level;
  for (int i = 0; i < 240; i++) sine_[i] = (float)sin(2 * M_PI * i / 240.0);
  for (int i = 0; i < 96; i++) ramp_[i] = (float)(0.5 - 0.5 * cos(M_PI * i / 96.0));  // 2 ms
}

void Synth::symbol(int position, int value, int16_t* out) const {
  const int k = SETS[mode_][position % 3][value] / 200;  // 200 Hz steps: sin(2 pi f i / 48000) = sine_[k i mod 240]
  const int n = SYMBOL_SAMPLES;
  int idx = 0;
  for (int i = 0; i < n; i++) {
    float env = i < 96 ? ramp_[i] : (i >= n - 96 ? ramp_[n - 1 - i] : 1.0f);
    float v = level_ * env * sine_[idx] * 32767.0f;
    out[i] = (int16_t)(v >= 0 ? (int)(v + 0.5f) : -(int)(-v + 0.5f));
    idx += k;
    if (idx >= 240) idx -= 240;
  }
}

// ------------------------------------------------------------------ decoder

bool Decoder::begin(Mode mode) {
  tables();
  end();
  mode_ = mode;
  share_ = (uint8_t(*)[12])malloc(SHARE_RING * sizeof(uint8_t[12]));
  if (!share_ || !zr_.allocate() || !zi_.allocate()) {
    end();
    return false;
  }

  const double fs = (double)SAMPLE_RATE / DECIMATION;  // 3000 Hz
  int k = 0;
  for (int s = 0; s < 3; s++)
    for (int v = 0; v < 4; v++) tones_[k++] = SETS[mode][s][v];
  for (int i = 1; i < 12; i++) {
    int v = tones_[i], j = i - 1;
    while (j >= 0 && tones_[j] > v) {
      tones_[j + 1] = tones_[j];
      j--;
    }
    tones_[j + 1] = v;
  }
  centre_ = (tones_[0] + tones_[11]) / 2.0f;
  window_ = (int)phpRound(0.010 * fs);
  sym_ = (float)(0.020 * fs);
  for (int t = 0; t < 12; t++) {
    double d = tones_[t] - centre_;
    for (int m = 0; m < window_; m++) {
      twr_[t][m] = (float)cos(-2 * M_PI * d * m / fs);
      twi_[t][m] = (float)sin(-2 * M_PI * d * m / fs);
    }
    double a = 2 * M_PI * d / fs;
    rc_[t] = (float)cos(a);
    rs_[t] = (float)sin(a);
  }
  for (int s = 0; s < 3; s++)
    for (int v = 0; v < 4; v++)
      for (int t = 0; t < 12; t++)
        if (tones_[t] == SETS[mode][s][v]) setIndex_[s][v] = t;
  for (int i = 0; i < 32; i++) {
    offset_[i] = (int)phpRound(((i + WINDOW_START) * sym_ + window_ - 1) / HOP);
    expected_[i] = (uint8_t)setIndex_[i % 3][PREAMBLE[i]];
  }
  span_ = offset_[31] + 1;
  for (int i = 0; i < 480; i++) {
    mixC_[i] = (int16_t)lrint(cos(-2 * M_PI * centre_ * i / SAMPLE_RATE) * 16384);
    mixS_[i] = (int16_t)lrint(sin(-2 * M_PI * centre_ * i / SAMPLE_RATE) * 16384);
  }
  ready_ = true;
  reset();
  return true;
}

void Decoder::end() {
  zr_.release();
  zi_.release();
  free(share_);
  share_ = nullptr;
  ready_ = false;
}

void Decoder::reset() {
  dcX_ = dcY_ = 0;
  mixIdx_ = decim_ = 0;
  i1r_ = i1i_ = i2r_ = i2i_ = i3r_ = i3i_ = 0;
  c1r_ = c1i_ = c2r_ = c2i_ = c3r_ = c3i_ = 0;
  levelAcc_ = 0;
  levelN_ = 0;
  count_ = 0;
  row_ = 0;
  for (int t = 0; t < 12; t++) xr_[t] = xi_[t] = 0;
  if (share_) memset(share_, 0, SHARE_RING * sizeof(uint8_t[12]));
  pending_ = false;
  queued_ = 0;
  doneUntil_ = -1;
  rd_.state = RD_IDLE;
}

bool Decoder::push(const int16_t* pcm, size_t n, Packet* out) {
  if (!ready_) return false;
  bool got = false;
  for (size_t i = 0; i < n; i++) {
    float x = pcm[i];
    float y = x - dcX_ + 0.995f * dcY_;  // DC blocker
    dcX_ = x;
    dcY_ = y;
    levelAcc_ += (double)y * y;
    if (++levelN_ >= 4800) {
      level_ = (float)sqrt(levelAcc_ / levelN_);
      levelAcc_ = 0;
      levelN_ = 0;
    }
    long s = lrintf(y);
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    int64_t pr = (int64_t)s * mixC_[mixIdx_];
    int64_t pi = (int64_t)s * mixS_[mixIdx_];
    if (++mixIdx_ == 480) mixIdx_ = 0;
    // third-order CIC, integer with wrap-around (exact)
    i1r_ += (uint64_t)pr;
    i1i_ += (uint64_t)pi;
    i2r_ += i1r_;
    i2i_ += i1i_;
    i3r_ += i2r_;
    i3i_ += i2i_;
    if (++decim_ == DECIMATION) {
      decim_ = 0;
      uint64_t t1r = i3r_ - c1r_, t1i = i3i_ - c1i_;
      c1r_ = i3r_;
      c1i_ = i3i_;
      uint64_t t2r = t1r - c2r_, t2i = t1i - c2i_;
      c2r_ = t1r;
      c2i_ = t1i;
      uint64_t o_r = t2r - c3r_, o_i = t2i - c3i_;
      c3r_ = t2r;
      c3i_ = t2i;
      addBaseband((float)(int64_t)o_r * BB_SCALE, (float)(int64_t)o_i * BB_SCALE);
      if (step(out)) got = true;
    }
  }
  return got;
}

void Decoder::addBaseband(float zr, float zi) {
  long k = count_;
  zr_[k & (RING - 1)] = zr;
  zi_[k & (RING - 1)] = zi;
  count_++;
  if (k > 0 && k % 3000 == 0 && k >= window_) {
    // Recompute the sliding DFT exactly once a second, so float error never builds up.
    for (int t = 0; t < 12; t++) {
      double a = 2 * M_PI * (tones_[t] - centre_) / ((double)SAMPLE_RATE / DECIMATION);
      double sr = 0, si = 0;
      for (int m = 0; m < window_; m++) {
        double r = zr_[(k - m) & (RING - 1)], i = zi_[(k - m) & (RING - 1)];
        double c = cos(a * (m + 1)), s = sin(a * (m + 1));
        sr += r * c - i * s;
        si += r * s + i * c;
      }
      xr_[t] = (float)sr;
      xi_[t] = (float)si;
    }
  } else {
    float o_r = 0, o_i = 0;
    if (k >= window_) {
      o_r = zr_[(k - window_) & (RING - 1)];
      o_i = zi_[(k - window_) & (RING - 1)];
    }
    float ar = zr - o_r, ai = zi - o_i;
    for (int t = 0; t < 12; t++) {
      float br = xr_[t] + ar, bi = xi_[t] + ai;
      xr_[t] = br * rc_[t] - bi * rs_[t];
      xi_[t] = br * rs_[t] + bi * rc_[t];
    }
  }
  if (k % HOP == 0) scan();
}

void Decoder::scan() {
  float p[12];
  for (int t = 0; t < 12; t++) p[t] = xr_[t] * xr_[t] + xi_[t] * xi_[t];
  uint8_t* sh = share_[row_ & (SHARE_RING - 1)];
  for (int g = 0; g < 3; g++) {
    const int* m = setIndex_[g];
    float total = p[m[0]] + p[m[1]] + p[m[2]] + p[m[3]] + 1e-30f;
    for (int q = 0; q < 4; q++) sh[m[q]] = (uint8_t)(p[m[q]] / total * 255.0f + 0.5f);
  }
  long first = row_ - span_ + 1;
  if (first >= 0) {
    int sum = 0;
    for (int i = 0; i < 32; i++) sum += share_[(first + offset_[i]) & (SHARE_RING - 1)][expected_[i]];
    float sc = sum / (32 * 255.0f);
    double start = (double)first * HOP;
    if (pending_ && start - pendStart_ >= sym_ / 2) {
      if (pendStart_ >= doneUntil_ && queued_ < 4) queue_[queued_++] = pendStart_;
      pending_ = false;
    }
    if (sc > 0.5f) {
      if (!pending_) {
        pending_ = true;
        pendStart_ = start;
        pendScore_ = sc;
      } else if (sc > pendScore_) {
        pendStart_ = start;
        pendScore_ = sc;
      }
    }
  }
  row_++;
}

bool Decoder::available(double upto) const { return upto < (double)count_; }

bool Decoder::kept(double from) const { return from >= (double)(count_ - RING + 2); }

float Decoder::power(long start, int t) const {
  float ar = 0, ai = 0;
  for (int m = 0; m < window_; m++) {
    long k = start + m;
    if (k < 0 || k >= count_) continue;
    float r = zr_[k & (RING - 1)], i = zi_[k & (RING - 1)];
    float c = twr_[t][m], s = twi_[t][m];
    ar += r * c - i * s;
    ai += r * s + i * c;
  }
  return ar * ar + ai * ai;
}

void Decoder::readRow(double at, int position, int count, float (*rows)[4], const float* gain) const {
  for (int i = 0; i < count; i++) {
    long idx = phpRound(at + (i + WINDOW_START) * sym_);
    const int* set = setIndex_[(position + i) % 3];
    float v[4], total = 1e-30f;
    for (int q = 0; q < 4; q++) {
      v[q] = power(idx, set[q]) / gain[set[q]];
      total += v[q];
    }
    for (int q = 0; q < 4; q++) rows[i][q] = v[q] / total;
  }
}

float Decoder::score(double at, int position, const uint8_t* values, int count, const float* gain) const {
  float rows[32][4];
  readRow(at, position, count, rows, gain);
  float s = 0;
  for (int i = 0; i < count; i++) s += rows[i][values[i]];
  return s / count;
}

bool Decoder::correct(const uint8_t* code, int n, int nsym, const float* margins, uint8_t* msg, int* bits) const {
  uint8_t tmp[MAX_PACKET];
  memcpy(tmp, code, n);
  int ml = rsDecode(tmp, n, nsym);
  if (ml < 0) {
    int order[MAX_PACKET];
    for (int i = 0; i < n; i++) order[i] = i;
    for (int i = 1; i < n; i++) {  // stable, least sure first
      int v = order[i], j = i - 1;
      while (j >= 0 && margins[order[j]] > margins[v]) {
        order[j + 1] = order[j];
        j--;
      }
      order[j + 1] = v;
    }
    const int ks[4] = {nsym / 4, nsym / 2, (3 * nsym) / 4, nsym};
    for (int q = 0; q < 4 && ml < 0; q++) {
      memcpy(tmp, code, n);
      ml = rsDecode(tmp, n, nsym, order, ks[q]);
    }
  }
  if (ml < 0) return false;
  memcpy(msg, tmp, ml);
  uint8_t fixed[MAX_PACKET + 48];
  rsEncode(msg, ml, nsym, fixed);
  int b = 0;
  for (int i = 0; i < n; i++) b += __builtin_popcount((unsigned)(code[i] ^ fixed[i]));
  *bits = b;
  return true;
}

void Decoder::launchNext() {
  while (queued_ > 0) {
    double c = queue_[0];
    for (int i = 1; i < queued_; i++) queue_[i - 1] = queue_[i];
    queued_--;
    if (c < doneUntil_ || !kept(c - 4)) continue;
    rd_.state = RD_REFINE;
    rd_.start = c;
    rd_.have = rd_.want = rd_.index = rd_.position = 0;
    return;
  }
}

bool Decoder::step(Packet* out) {
  for (;;) {
    if (rd_.state == RD_IDLE) {
      if (queued_ == 0) return false;
      launchNext();
      if (rd_.state == RD_IDLE) return false;
    }

    if (rd_.state == RD_REFINE) {
      if (!available(rd_.start + 3 + (31 + WINDOW_START) * sym_ + window_ + 1)) return false;
      if (!kept(rd_.start - 4)) {
        rd_.state = RD_IDLE;
        continue;
      }
      float flat[12];
      for (int t = 0; t < 12; t++) flat[t] = 1.0f;
      double best = rd_.start;
      float bs = score(rd_.start, 0, PREAMBLE, 32, flat);
      const int shifts[6] = {-3, -2, -1, 1, 2, 3};
      for (int q = 0; q < 6; q++) {
        float s = score(rd_.start + shifts[q], 0, PREAMBLE, 32, flat);
        if (s > bs) {
          best = rd_.start + shifts[q];
          bs = s;
        }
      }
      if (bs < 0.5f) {
        rd_.state = RD_IDLE;
        continue;
      }
      // Each tone's received level while it was the one sent in the preamble.
      float heard[12][32];
      int nh[12] = {0};
      for (int i = 0; i < 32; i++) {
        int t = expected_[i];
        heard[t][nh[t]++] = power(phpRound(best + (i + WINDOW_START) * sym_), t);
      }
      float g[12];
      for (int t = 0; t < 12; t++) {
        if (!nh[t]) {
          g[t] = 1.0f;
          continue;
        }
        float* v = heard[t];
        for (int i = 1; i < nh[t]; i++) {
          float x = v[i];
          int j = i - 1;
          while (j >= 0 && v[j] > x) {
            v[j + 1] = v[j];
            j--;
          }
          v[j + 1] = x;
        }
        g[t] = v[nh[t] / 2] > 1e-30f ? v[nh[t] / 2] : 1e-30f;
      }
      float sorted[12];
      memcpy(sorted, g, sizeof(g));
      for (int i = 1; i < 12; i++) {
        float x = sorted[i];
        int j = i - 1;
        while (j >= 0 && sorted[j] > x) {
          sorted[j + 1] = sorted[j];
          j--;
        }
        sorted[j + 1] = x;
      }
      float median = sorted[6];
      for (int t = 0; t < 12; t++) rd_.gain[t] = g[t] / median;
      rd_.at = best + 32 * sym_;
      rd_.position = 32;
      rd_.index = 0;
      rd_.have = 0;
      rd_.want = 4 + HEADER_PARITY;
      rd_.markerDone = false;
      rd_.state = RD_HEADER;
      continue;
    }

    // RD_HEADER or RD_BODY: read bytes as the sound arrives.
    while (rd_.have < rd_.want) {
      if (rd_.index % BLOCK == 0 && !rd_.markerDone) {
        const double reach = 16 * 0.001 * ((double)SAMPLE_RATE / DECIMATION);
        if (!available(rd_.at + reach + (7 + WINDOW_START) * sym_ + window_ + 1)) return false;
        if (!kept(rd_.at - reach - 2)) {
          rd_.state = RD_IDLE;
          break;
        }
        double best = rd_.at;
        float bs = -1.0f;
        for (double ms = -16.0; ms <= 16.0; ms += 0.5) {
          double cand = rd_.at + ms * 0.001 * ((double)SAMPLE_RATE / DECIMATION);
          float s = score(cand, rd_.position, MARKER, 8, rd_.gain);
          if (s > bs) {
            best = cand;
            bs = s;
          }
        }
        rd_.at = best + 8 * sym_;
        rd_.position += 8;
        rd_.markerDone = true;
      }
      if (!available(rd_.at + (3 + WINDOW_START) * sym_ + window_ + 1)) return false;
      float rows[4][4];
      readRow(rd_.at, rd_.position, 4, rows, rd_.gain);
      int value = 0;
      float margin = 1.0f;
      for (int r = 0; r < 4; r++) {
        int o0 = 0;
        for (int q = 1; q < 4; q++)
          if (rows[r][q] > rows[r][o0]) o0 = q;
        int o1 = -1;
        for (int q = 0; q < 4; q++)
          if (q != o0 && (o1 < 0 || rows[r][q] > rows[r][o1])) o1 = q;
        value = (value << 2) | o0;
        float m = rows[r][o0] - rows[r][o1];
        if (m < margin) margin = m;
      }
      rd_.bytes[rd_.have] = (uint8_t)value;
      rd_.margins[rd_.have] = margin;
      rd_.have++;
      rd_.at += 4 * sym_;
      rd_.position += 4;
      rd_.index++;
      rd_.markerDone = false;
    }
    if (rd_.state == RD_IDLE) continue;

    uint8_t msg[MAX_PACKET];
    int bits = 0;
    if (rd_.state == RD_HEADER) {
      if (!correct(rd_.bytes, rd_.want, HEADER_PARITY, rd_.margins, msg, &bits) || msg[0] != 'A' || msg[1] != 'S' ||
          msg[2] != VERSION || msg[3] < 1 || msg[3] > MAX_BYTES) {
        rd_.state = RD_IDLE;
        continue;
      }
      memcpy(rd_.header, msg, 4);
      rd_.headerBits = bits;
      rd_.length = msg[3];
      rd_.have = 0;
      rd_.want = rd_.length + 4 + bodyParity(rd_.length);
      rd_.state = RD_BODY;
      continue;
    }

    // RD_BODY
    bool ok = correct(rd_.bytes, rd_.want, bodyParity(rd_.length), rd_.margins, msg, &bits);
    if (ok) {
      uint32_t c = crc32(msg, rd_.length, crc32(rd_.header, 4));
      ok = msg[rd_.length] == (uint8_t)(c >> 24) && msg[rd_.length + 1] == (uint8_t)(c >> 16) &&
           msg[rd_.length + 2] == (uint8_t)(c >> 8) && msg[rd_.length + 3] == (uint8_t)c;
    }
    if (!ok) {
      rd_.state = RD_IDLE;
      continue;
    }
    out->len = rd_.length;
    memcpy(out->data, msg, rd_.length);
    out->correctedBits = rd_.headerBits + bits;
    doneUntil_ = rd_.at;
    rd_.state = RD_IDLE;
    int keep = 0;
    for (int i = 0; i < queued_; i++)
      if (queue_[i] >= doneUntil_) queue_[keep++] = queue_[i];
    queued_ = keep;
    if (pending_ && pendStart_ < doneUntil_) pending_ = false;
    return true;
  }
}

}  // namespace earshot

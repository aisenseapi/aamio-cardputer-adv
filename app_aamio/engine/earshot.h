// aisense-audio-v2 (Earshot) for ESP32: the same sound aamio_earshot/codec.py makes and reads.
//
// Each 20 ms symbol carries two bits as one of four tones; symbol position k uses tone set k % 3.
// Packet: 32-symbol preamble, an 8-symbol marker before every 16 bytes, then the bytes (four
// symbols each, most significant pair first): header "AS", 3, length + 8 Reed-Solomon bytes,
// then payload + CRC32(header + payload) + 16 + 2 * ((n + 4) / 16) Reed-Solomon bytes.
//
// The decoder is a streaming port of codec.py: the same CIC baseband, sliding-DFT preamble
// search, per-tone gain from the preamble, marker re-timing and Reed-Solomon with erasures,
// but it reads the packet while the sound arrives instead of from a whole recording.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "../earshot_pages.h"

namespace earshot {

constexpr int SAMPLE_RATE = 48000;   // what the decoder and the synthesizer run at
constexpr int SYMBOL_SAMPLES = 960;  // 20 ms
constexpr int MAX_BYTES = 128;
constexpr int MAX_PACKET = 4 + 8 + MAX_BYTES + 4 + 16 + 2 * ((MAX_BYTES + 4) / 16);
constexpr int MAX_SYMBOLS = 32 + 8 * ((MAX_PACKET + 15) / 16) + 4 * MAX_PACKET;

enum Mode : uint8_t { MODE_AUDIBLE = 0, MODE_HIGH = 1, MODE_ULTRASOUND = 2 };

// ---- packet ----
uint32_t crc32(const uint8_t* data, size_t len, uint32_t crc = 0);
int bodyParity(int length);
int packetBytes(const uint8_t* payload, int len, uint8_t* out);  // returns bytes written, or -1
int symbols(const uint8_t* payload, int len, uint8_t* out);      // values 0..3; returns count, or -1
int toneFor(Mode mode, int position, int value);                 // Hz

// ---- Reed-Solomon over GF(256), polynomial 0x11d, first root 0 ----
int rsEncode(const uint8_t* msg, int len, int nsym, uint8_t* out);  // out = msg + parity; returns len + nsym
// Corrects data[0..n) in place; returns the message length (n - nsym) or -1.
int rsDecode(uint8_t* data, int n, int nsym, const int* erasures = nullptr, int ne = 0);

// ---- synthesizer: 48 kHz mono int16, one symbol at a time ----
// Every tone is a multiple of 200 Hz, so at 48 kHz each one repeats every 240 samples: one sine table of
// 240 values serves all twelve (1 KB instead of a 23 KB table of finished tones).
class Synth {
 public:
  void begin(Mode mode, float level = 0.8f);
  // The 960 samples of one symbol into out.
  void symbol(int position, int value, int16_t* out) const;
  Mode mode() const { return mode_; }

 private:
  Mode mode_ = MODE_AUDIBLE;
  float level_ = 0.8f;
  float sine_[240];
  float ramp_[96];
};

// ---- streaming decoder ----
struct Packet {
  uint8_t data[MAX_BYTES];
  int len;
  int correctedBits;
};

class Decoder {
 public:
  bool begin(Mode mode = MODE_AUDIBLE);  // allocates about 38 KB
  void end();
  void reset();
  // Feed 48 kHz mono samples. Returns true when a packet was read (copied into *out).
  bool push(const int16_t* pcm, size_t n, Packet* out);
  bool reading() const { return rd_.state != RD_IDLE; }
  float level() const { return level_; }  // recent input RMS, for diagnostics

 private:
  enum RdState : uint8_t { RD_IDLE, RD_REFINE, RD_HEADER, RD_BODY };
  struct Reader {
    RdState state = RD_IDLE;
    double start = 0, at = 0;
    int position = 0, index = 0;
    float gain[12];
    uint8_t bytes[MAX_PACKET];
    float margins[MAX_PACKET];
    int have = 0, want = 0;
    bool markerDone = false;
    uint8_t header[4];
    int headerBits = 0;
    int length = 0;
  };

  void addBaseband(float zr, float zi);
  void scan();  // preamble search on the newest baseband sample
  bool step(Packet* out);  // advance the reader; true when a packet is complete
  bool available(double upto) const;
  bool kept(double from) const;
  float power(long start, int tone) const;
  void readRow(double at, int position, int count, float (*rows)[4], const float* gain) const;
  float score(double at, int position, const uint8_t* values, int count, const float* gain) const;
  bool correct(const uint8_t* code, int n, int nsym, const float* margins, uint8_t* msg, int* bits) const;
  void launchNext();

  Mode mode_ = MODE_AUDIBLE;
  bool ready_ = false;

  // plan
  float centre_ = 0;
  int tones_[12];
  int setIndex_[3][4];
  int window_ = 30;      // samples in a 10 ms window at 3 kHz
  float sym_ = 60;       // baseband samples per symbol
  float twr_[12][32], twi_[12][32];
  float rc_[12], rs_[12];
  int offset_[32];
  uint8_t expected_[32];
  int span_ = 0;

  // input stage
  float dcX_ = 0, dcY_ = 0;
  int16_t mixC_[480], mixS_[480];
  int mixIdx_ = 0, decim_ = 0;
  uint64_t i1r_ = 0, i1i_ = 0, i2r_ = 0, i2i_ = 0, i3r_ = 0, i3i_ = 0;
  uint64_t c1r_ = 0, c1i_ = 0, c2r_ = 0, c2i_ = 0, c3r_ = 0, c3i_ = 0;
  float level_ = 0;
  double levelAcc_ = 0;
  int levelN_ = 0;

  // baseband ring
  static constexpr int RING = 4096;  // 1.37 s at 3 kHz: the reader follows the sound, it never looks back further
  SampleRing<RING> zr_, zi_;
  long count_ = 0;  // baseband samples so far

  // sliding DFT and preamble score
  float xr_[12], xi_[12];
  static constexpr int SHARE_RING = 512;
  uint8_t (*share_)[12] = nullptr;  // tone shares 0..1 as 0..255: 6 KB instead of 24
  long row_ = 0;
  bool pending_ = false;
  double pendStart_ = 0;
  float pendScore_ = 0;
  double queue_[4];
  int queued_ = 0;
  double doneUntil_ = -1;

  Reader rd_;
};

}  // namespace earshot

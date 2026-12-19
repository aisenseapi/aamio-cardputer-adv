#include "aamio_engine.h"

#include <atomic>
#include <cstring>
#include <memory>
#include <new>

#include <sodium.h>

#include "carry.h"
#include "earshot.h"
#include "selftest.h"

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

namespace aamio {
namespace {

// The pilot's carry implementation shares scratch buffers across sessions.
// Its callbacks have no context argument, so run one diagnostic at a time.
std::atomic_flag busy = ATOMIC_FLAG_INIT;
constexpr const char* kNoMemory = "Low memory. Close other apps.";

enum class Operation { Message, Vectors, Earshot };

struct Trial {
  Operation operation;
  const char* text = nullptr;
  int length = 0;
  uint64_t count = 0;
  int deliveries = 0;
  int receipts = 0;
  bool contentMatches = false;
  bool confirmed = false;
};

Trial* active = nullptr;

void randomBytes(int, uint8_t* out, size_t n) { randombytes_buf(out, n); }

// The counter only lives as long as the newly generated local keys.
uint64_t nextCount() { return ++active->count; }

void received(const uint8_t* bytes, int length) {
  ++active->deliveries;
  active->contentMatches = length == active->length && std::memcmp(bytes, active->text, length) == 0;
}

void acknowledged(uint32_t counter, bool confirmed) {
  ++active->receipts;
  active->confirmed = confirmed && counter == 1;
}

struct Endpoint {
  carry::Keys keys;
  carry::Peer peer;
  carry::Machine session;

  bool generate() {
    uint8_t seed[32];
    randombytes_buf(seed, sizeof(seed));
    const bool ok = carry::keysFromSeed(seed, &keys);
    sodium_memzero(seed, sizeof(seed));
    return ok;
  }

  ~Endpoint() {
    sodium_memzero(&keys, sizeof(keys));
    sodium_memzero(&session, sizeof(session));
  }
};

// Only one envelope is in transit. Reuse its buffer for the reassembled
// packet and pass the complete envelope to the opposite peer.
struct Wire {
  carry::Reassembly receiver;
  uint8_t envelope[carry::MAX_ENV];
  uint8_t frames[carry::MAX_FRAMES][carry::FRAME_MAX];
  int sizes[carry::MAX_FRAMES];

  bool transfer(Endpoint& from, Endpoint& to, uint32_t now) {
    int length = 0;
    if (!from.session.pop(envelope, &length)) return false;
    const int n = carry::split(envelope, length, frames, sizes, carry::MAX_FRAMES);
    if (n <= 0) return false;
    for (int i = 0; i < n; ++i) {
      const int got = receiver.add(frames[i], sizes[i], now, envelope, sizeof(envelope));
      if (got != (i + 1 == n ? length : 0)) return false;
    }
    to.session.receive(envelope, length, now);
    return true;
  }
};

const char* exchange(Trial& trial) {
  // Separate allocations avoid depending on a single large free heap block.
  std::unique_ptr<Endpoint> sender(new (std::nothrow) Endpoint);
  std::unique_ptr<Endpoint> recipient(new (std::nothrow) Endpoint);
  std::unique_ptr<Wire> wire(new (std::nothrow) Wire);
  if (!sender || !recipient || !wire) return kNoMemory;
  if (!sender->generate() || !recipient->generate() ||
      !carry::peerFromPk(recipient->keys.pk, &sender->peer) ||
      !carry::peerFromPk(sender->keys.pk, &recipient->peer)) {
    return "Could not create test keys.";
  }
  const carry::Hooks sendHooks = {randomBytes, nextCount, nullptr, acknowledged, nullptr};
  const carry::Hooks receiveHooks = {randomBytes, nextCount, received, nullptr, nullptr};
  sender->session.begin(&sender->keys, &sender->peer, sendHooks);
  recipient->session.begin(&recipient->keys, &recipient->peer, receiveHooks);
  wire->receiver.clear();
  // Fixed logical time steps. No network, timers, retries or saved identity.
  if (!sender->session.send(reinterpret_cast<const uint8_t*>(trial.text), trial.length, 1) ||
      !wire->transfer(*sender, *recipient, 2) ||   // ASK
      !wire->transfer(*recipient, *sender, 3) ||   // CHALLENGE
      !wire->transfer(*sender, *recipient, 4)) {  // OPEN
    return "Could not open a test session.";
  }
  if (!wire->transfer(*sender, *recipient, 5) || trial.deliveries != 1 || !trial.contentMatches)
    return "Message check failed.";
  if (!wire->transfer(*recipient, *sender, 6) || trial.receipts != 1 || !trial.confirmed ||
      sender->session.busy() || recipient->session.busy())
    return "Receipt check failed.";
  return nullptr;
}

struct Audio {
  earshot::Synth synth;
  earshot::Decoder decoder;
  uint8_t symbols[earshot::MAX_SYMBOLS];
  int16_t samples[earshot::SYMBOL_SAMPLES];
  ~Audio() { decoder.end(); }
};

const char* checkAudio() {
  // Feed the actual streaming decoder one 20 ms symbol at a time. Silence
  // matches the ADV pilot's 240 ms lead and 200 ms tail. No audio devices.
  static constexpr uint8_t payload[] = {'a', 'a', 'm', 'i', 'o'};
  std::unique_ptr<Audio> audio(new (std::nothrow) Audio);
  if (!audio || !audio->decoder.begin(earshot::MODE_HIGH)) return kNoMemory;
  audio->synth.begin(earshot::MODE_HIGH);
  const int count = earshot::symbols(payload, sizeof(payload), audio->symbols);
  if (count <= 0) return "Earshot encoding failed.";
  earshot::Packet packet{};
  for (int i = -12; i < count + 10; ++i) {
    if (i >= 0 && i < count)
      audio->synth.symbol(i, audio->symbols[i], audio->samples);
    else
      std::memset(audio->samples, 0, sizeof(audio->samples));
    if (audio->decoder.push(audio->samples, earshot::SYMBOL_SAMPLES, &packet)) {
      if (packet.len != static_cast<int>(sizeof(payload)) ||
          std::memcmp(packet.data, payload, sizeof(payload)) != 0)
        return "Earshot data mismatch.";
      return nullptr;
    }
#ifdef ESP_PLATFORM
    if (i % 24 == 0) vTaskDelay(1);
#endif
  }
  return "Earshot decoding failed.";
}

void discardTestLog(const char*) {}

const char* run(Trial& trial) {
  if (trial.operation == Operation::Earshot) return checkAudio();
  if (!carry::init()) return "Could not start libsodium.";
  if (trial.operation == Operation::Vectors)
    return carrySelftest(discardTestLog) ? nullptr : "Protocol test failed.";
  active = &trial;
  const char* error = exchange(trial);
  active = nullptr;
  return error;
}

#ifdef ESP_PLATFORM
struct Job {
  Trial* trial;
  const char* error = nullptr;
  std::atomic<bool> done{false};
};

void worker(void* arg) {
  auto* job = static_cast<Job*>(arg);
  job->error = run(*job->trial);
  job->done.store(true, std::memory_order_release);
  vTaskDelete(nullptr);
}
#endif

const char* execute(Trial& trial) {
  if (busy.test_and_set(std::memory_order_acquire)) return "A test is already running.";
  const char* error;
#ifdef ESP_PLATFORM
  // IDF specifies stack depth in bytes. Keep libsodium off the launcher stack.
  Job job{&trial};
  if (xTaskCreate(worker, "aamio_check", 16 * 1024, &job, tskIDLE_PRIORITY + 1, nullptr) == pdPASS) {
    while (!job.done.load(std::memory_order_acquire)) vTaskDelay(1);
    error = job.error;
  } else {
    error = kNoMemory;
  }
#else
  error = run(trial);
#endif
  busy.clear(std::memory_order_release);
  return error;
}

}  // namespace

bool roundTrip(const char* text, const char** status) {
  int size = 0;
  if (text) {
    while (size <= carry::MAX_CONTENT && text[size]) ++size;
  }
  Trial trial{Operation::Message, text, size};
  const char* error = size == 0 ? "Enter a test message."
                      : size > carry::MAX_CONTENT ? "Use a shorter test message."
                      : execute(trial);
  if (status) *status = error ? error : "Local receipt verified.";
  return error == nullptr;
}

bool selfTest(const char** status) {
  Trial trial{Operation::Vectors};
  const char* error = execute(trial);
  if (status) *status = error ? error : "Protocol checks passed.";
  return error == nullptr;
}

bool earshotTest(const char** status) {
  Trial trial{Operation::Earshot};
  const char* error = execute(trial);
  if (status) *status = error ? error : "Earshot High decoded in memory.";
  return error == nullptr;
}

}  // namespace aamio

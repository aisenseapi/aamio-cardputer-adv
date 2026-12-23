// SPDX-License-Identifier: MIT
#include "sound.h"
#include "services.h"
#include "inbox.h"
#include "engine/earshot.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <hal.h>

namespace adv {
namespace {

constexpr auto rate = earshot::SAMPLE_RATE;
constexpr auto samples = earshot::SYMBOL_SAMPLES;
static_assert(inbox::packetSize <= earshot::MAX_BYTES);
constexpr char memoryError[] = "Low memory. Close other apps and retry.";
constexpr char stopped[] = "Stopped.";

bool printable(const uint8_t* bytes, size_t n)
{
    if (n == 0 || n > earshot::MAX_BYTES) return false;
    for (size_t i = 0; i < n; ++i) {
        if (bytes[i] < 32 || bytes[i] > 126) return false;
    }
    return true;
}

bool spareMemory()
{
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= 16 * 1024;
}

const char* play(const uint8_t* bytes, size_t length, earshot::Mode mode, bool contact)
{
    auto& hw = GetHAL();
    auto& speaker = hw.speaker;
    constexpr int channel = 0;
    if (!speaker.isEnabled()) return "Speaker unavailable.";
    if (!speaker.getVolume() || !speaker.getChannelVolume(channel)) return "Speaker is muted.";
    if (speaker.config().sample_rate != rate) return "Speaker needs 48 kHz.";

    // M5Unified queues two pointers. Generate into a third buffer to avoid
    // changing data still owned by the mixer, and keep both slots fed.
    struct Output {
        earshot::Synth synth;
        uint8_t symbols[earshot::MAX_SYMBOLS];
        int16_t pcm[3][samples * 2];
    };
    std::unique_ptr<Output> tx(new (std::nothrow) Output);
    if (!tx || !spareMemory()) return memoryError;
    tx->synth.begin(mode, 0.25f);
    const int count = earshot::symbols(bytes, length, tx->symbols);
    if (count <= 0) return "Could not encode sound.";
    if (cancelled()) return stopped;
    bool wasRunning = speaker.isRunning();
    if (!wasRunning && !speaker.begin()) return "Speaker could not start.";
    const uint32_t started = hw.millis();
    const char* error = nullptr;
    progress(contact ? "Playing contact" : "Playing text");
    // Match the pilot's 240 ms lead and 200 ms tail at 20 ms per symbol.
    for (int p = -12, slot = 0; p < count + 10; p += 2, slot = (slot + 1) % 3) {
        auto* block = tx->pcm[slot];
        for (int j = 0; j < 2; ++j) {
            const int k = p + j;
            auto* dst = block + j * samples;
            if (k >= 0 && k < count) tx->synth.symbol(k, tx->symbols[k], dst);
            else std::memset(dst, 0, samples * sizeof(*dst));
        }
        const uint32_t wait = hw.millis();
        while (speaker.isPlaying(channel) >= 2 && !cancelled() && hw.millis() - wait < 350)
            vTaskDelay(1);
        if (cancelled()) { error = stopped; break; }
        if (speaker.isPlaying(channel) >= 2 ||
            !speaker.playRaw(block, samples * 2, rate, false, 1, channel)) {
            error = "Speaker stalled. Try again.";
            break;
        }
    }
    const uint32_t wait = hw.millis();
    while (!error && speaker.isPlaying(channel) && hw.millis() - wait < 500) {
        if (cancelled()) error = stopped;
        else vTaskDelay(1);
    }
    if (!error && (speaker.isPlaying(channel) ||
                   hw.millis() - started < static_cast<uint32_t>(count * 20)))
        error = "Playback incomplete. Try again.";
    // A stopped mixer may still hold a pointer into tx. Join it before free.
    if (error || !wasRunning) {
        speaker.end();
        tx.reset();
        if (wasRunning && !speaker.begin()) return "Speaker needs a restart.";
    }
    return error;
}

struct InputRing {
    int16_t pcm[3][samples];
};

struct Capture {
    earshot::Decoder decoder;
    std::unique_ptr<InputRing> ring{new (std::nothrow) InputRing};
    bool pendingStart = false;
    ~Capture() { decoder.end(); }
};

const char* readAudio(Capture& rx, earshot::Packet& packet, bool contact)
{
    auto& hw = GetHAL();
    auto& mic = hw.mic;
    if (!mic.begin()) return "Microphone could not start.";
    if (cancelled()) return stopped;
    auto& pcm = rx.ring->pcm;
    if (!mic.record(pcm[0], samples, rate)) return "Microphone unavailable.";
    rx.pendingStart = true;
    const uint32_t start = hw.millis();
    while (!mic.isRecording() && hw.millis() - start < 200) vTaskDelay(1);
    if (!mic.isRecording()) return "No microphone data. Restart ADV.";
    rx.pendingStart = false;
    if (!mic.record(pcm[1], samples, rate)) return "Microphone unavailable.";
    const char* waiting = contact ? "Listening for contact" : "Listening for text";
    progress(waiting);
    bool reading = false;
    for (int slot = 0; hw.millis() - start < 30000; slot = (slot + 1) % 3) {
        const uint32_t wait = hw.millis();
        while (mic.isRecording() > 1 && hw.millis() - wait < 350 && !cancelled())
            vTaskDelay(1);
        if (cancelled()) return stopped;
        if (mic.isRecording() > 1) return "Microphone stalled. Try again.";
        // The oldest block has finished. Queue another before decoding.
        if (!mic.record(pcm[(slot + 2) % 3], samples, rate))
            return "Could not read microphone.";
        if (rx.decoder.push(pcm[slot], samples, &packet)) return nullptr;
        if (reading != rx.decoder.reading()) {
            reading = !reading;
            progress(reading ? (contact ? "Receiving contact" : "Receiving text") : waiting);
        }
    }
    return "No packet. Match the mode and try closer.";
}

const char* listenOnce(earshot::Mode mode, bool contact, Result& out)
{
    // If the M5 driver ever stalls with DMA destinations outstanding, keep
    // those buffers alive and empty until reboot instead of leaving a stale
    // pointer that the factory Record app might later use.
    static std::unique_ptr<InputRing> stalled;
    if (stalled) return "Restart ADV to use the microphone.";
    auto& hw = GetHAL();
    auto& mic = hw.mic;
    if (!mic.isEnabled()) return "Microphone unavailable.";
    // The ADV shares the codec clock. Use one direction at a time.
    const bool resume = hw.speaker.isRunning();
    const auto original = mic.config();
    if (resume) hw.speaker.end();
    earshot::Packet packet{};
    const char* error = memoryError;
    {
        std::unique_ptr<Capture> rx(new (std::nothrow) Capture);
        if (rx && rx->ring && rx->decoder.begin(mode) && spareMemory() && !cancelled()) {
            auto cfg = original;
            cfg.sample_rate = rate;
            cfg.over_sampling = 1;
            cfg.noise_filter_level = 0;
            cfg.magnification = 16;
            mic.config(cfg);
            error = readAudio(*rx, packet, contact);
            // The mic driver retains its pending destination pointers on end.
            // Drain the last two 20 ms blocks, also when cancelled.
            const uint32_t wait = hw.millis();
            while (mic.isRecording() && hw.millis() - wait < 450) vTaskDelay(1);
            const bool pending = rx->pendingStart || mic.isRecording();
            mic.end();
            mic.config(original);
            std::memset(rx->ring.get(), 0, sizeof(InputRing));
            if (pending) {
                stalled = std::move(rx->ring);
                error = "Microphone stalled. Restart ADV.";
            }
        }
    }
    if (resume && !hw.speaker.begin()) return "Speaker needs a restart.";
    if (cancelled()) return stopped;
    if (error) return error;
    // Verify only after closing the microphone and freeing decoder memory.
    // Signed cards are binary and must never fall through to the text path.
    if (contact) {
        if (packet.len != inbox::packetSize ||
            !inbox::parsePacket(packet.data, packet.len, out.text))
            return "Contact not accepted. Check both clocks and play a fresh card from the other device.";
        out.cardUntil = (uint32_t(packet.data[4]) << 24) | (uint32_t(packet.data[5]) << 16) |
                        (uint32_t(packet.data[6]) << 8) | uint32_t(packet.data[7]);
    } else {
        if (packet.len <= 0 || !printable(packet.data, packet.len))
            return "Expected plain text. Use Listen for contact for a signed card.";
        std::memcpy(out.text, packet.data, packet.len);
        out.text[packet.len] = 0;
    }
    return nullptr;
}

void runSound(bool listen, bool contact, const char* text, unsigned mode, Result& out)
{
    out.ok = false;
    out.text[0] = 0;
    const char* error = nullptr;
    auto& hw = GetHAL();
    const uint32_t start = hw.millis();
    while (hw.speaker.isPlaying() && !cancelled() && hw.millis() - start < 400) vTaskDelay(1);
    if (cancelled()) error = stopped;
    else if (mode > earshot::MODE_ULTRASOUND) error = "Choose an Earshot mode.";
    else if (hw.mic.isRunning() || hw.speaker.isPlaying()) error = "Audio busy. Try again.";
    else {
        const auto selected = static_cast<earshot::Mode>(mode);
        if (listen) {
            error = listenOnce(selected, contact, out);
        } else if (contact) {
            uint8_t packet[inbox::packetSize];
            error = inbox::contactPacket(packet) ? play(packet, sizeof(packet), selected, true)
                                                : "Open an inbox first and check the clock.";
        } else {
            const size_t n = text ? strnlen(text, earshot::MAX_BYTES + 1) : 0;
            const auto* bytes = reinterpret_cast<const uint8_t*>(text);
            error = printable(bytes, n) ? play(bytes, n, selected, false)
                                        : "Use 1 to 128 plain text characters.";
        }
    }
    out.ok = !error;
    // The menu shows detail as a short heading and scrolls the body.
    const char* title = contact ? (listen ? "Check contact" : "Contact played")
                                : (listen ? "Text received" : "Text played");
    std::snprintf(out.detail, sizeof(out.detail), "%s", error ? "Earshot" : title);
    if (error || !listen) {
        const char* hint = contact ? "Compare the full public key on both devices before using this contact."
                                   : "Ask the listener to check the text. Sound sends no receipt.";
        std::snprintf(out.text, sizeof(out.text), "%s", error ? error : hint);
    }
}

}  // namespace

void sound(bool listen, const char* text, unsigned mode, Result& out)
{
    runSound(listen, false, text, mode, out);
}

void soundContact(bool listen, unsigned mode, Result& out)
{
    runSound(listen, true, nullptr, mode, out);
}

}  // namespace adv

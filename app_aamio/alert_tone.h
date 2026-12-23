// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstdint>

#ifndef ADV_HOST_UI
#include <hal.h>
#endif

namespace adv {
enum class Alert { Poke, Message, Expiry };
namespace cue {
constexpr unsigned rate = 16000, length = rate * 188 / 1000;
constexpr int16_t wave[] = {
    0,431,858,1277,1684,2074,2445,2791,3111,3401,3658,3880,
    4065,4211,4315,4379,4400,4379,4315,4211,4065,3880,3658,3401,
    3111,2791,2445,2074,1684,1277,858,431,0,-431,-858,-1277,
    -1684,-2074,-2445,-2791,-3111,-3401,-3658,-3880,-4065,-4211,-4315,-4379,
    -4400,-4379,-4315,-4211,-4065,-3880,-3658,-3401,-3111,-2791,-2445,-2074,
    -1684,-1277,-858,-431
};
constexpr std::array<int16_t, length> notes(Alert kind) {
    std::array<int16_t, length> pcm{};
    for (unsigned i = 0; i < length; ++i) {
        const bool second = i >= 94 * 16;
        if (!second && i >= 70 * 16) continue;
        const unsigned hz = kind==Alert::Expiry ? 660 : kind==Alert::Message ? (second ? 659 : 880) : (second ? 988 : 784);
        const unsigned t = second ? i - 94 * 16 : i;
        const unsigned left = (second ? length : 70 * 16) - i - 1;
        int sample = wave[((t * hz * 64u + rate/2) / rate) % 64];
        if (t < 96) sample = sample * int(t) / 96;
        if (left < 256) sample = sample * int(left) / 256;
        pcm[i] = static_cast<int16_t>(sample);
    }
    return pcm;
}
} // namespace cue

#ifdef ADV_HOST_UI
inline int lastAlertTone = 0;
inline void alertTone(Alert kind) { lastAlertTone = int(kind)+1; }
#else
inline void alertTone(Alert kind) {
    auto& speaker = GetHAL().speaker;
    constexpr int channel = 1;
    if (!speaker.isEnabled() || !speaker.getVolume() || !speaker.getChannelVolume(channel) ||
        speaker.isPlaying()) return;
    static uint32_t last = 0;
    const uint32_t now = GetHAL().millis();
    if (last && now - last < 1500) return;
    // M5Unified keeps the buffer pointer until playback completes.
    static constexpr auto poke = cue::notes(Alert::Poke);
    static constexpr auto incoming = cue::notes(Alert::Message);
    static constexpr auto ended = cue::notes(Alert::Expiry);
    const auto& pcm = kind==Alert::Expiry ? ended : kind==Alert::Message ? incoming : poke;
    if (speaker.playRaw(pcm.data(), pcm.size(), cue::rate, false, 1, channel)) last = now;
}
#endif
} // namespace adv

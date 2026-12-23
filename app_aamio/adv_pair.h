/*
 * SPDX-FileCopyrightText: 2026 AI SENSE AS
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <cJSON.h>
#include <cstdint>
#include <string>

namespace adv::pair {

// One HTTPS contact. The other owner starts (A), this ADV joins (B).
// The caller serializes operations, verifies the sealed sender against the
// original full public key and never starts another attempt on the same post.
struct State {
    void reset();
    bool start(const char* post, const char* ownKey, const char* peerKey, unsigned ttlSeconds = 3600);
    bool take(const cJSON* pairObject);
    // A nonempty result goes in data.aamio_pair. Call sent once after the
    // write, including sent(false) for an uncertain or cancelled attempt.
    std::string prepare(const char* action, const char* code = nullptr);
    void sent(bool accepted);
    bool agreed() const;
    const char* status() const;
    const char* digits() const;

private:
    enum class Phase : uint8_t { Idle, Waiting, Asked, Joined, Code, WaitYes, Agreed, Over };
    enum class Pending : uint8_t { None, Join, Yes, No };
    Phase phase_{Phase::Idle};
    Pending pending_{Pending::None};
    bool heardYes_{};
    int64_t expires_{};
    char id_[129]{}, own_[44]{}, peer_[44]{}, commit_[65]{}, mine_[33]{}, theirs_[65]{}, code_[7]{};

    bool expired() const;
    void end();
    bool reveal(const char* number);
};

}  // namespace adv::pair

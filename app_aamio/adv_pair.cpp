/*
 * SPDX-FileCopyrightText: 2026 AI SENSE AS
 * SPDX-License-Identifier: MIT
 */
#include "adv_pair.h"
#include <sodium.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace adv::pair {
namespace {

using Byte = unsigned char;

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

bool same(const char* a, const char* b) {
    return a && b && std::strcmp(a, b) == 0;
}

bool validKey(const char* key) {
    if (!key || std::strlen(key) != 43) return false;
    Byte raw[crypto_sign_PUBLICKEYBYTES], box[crypto_box_PUBLICKEYBYTES];
    size_t n = 0;
    constexpr auto variant = sodium_base64_VARIANT_URLSAFE_NO_PADDING;
    char encoded[44];
    return sodium_base642bin(raw, sizeof(raw), key, 43, nullptr, &n, nullptr, variant) == 0 &&
           n == sizeof(raw) && same(sodium_bin2base64(encoded, sizeof(encoded), raw, n, variant), key) &&
           crypto_sign_ed25519_pk_to_curve25519(box, raw) == 0;
}

bool validId(const char* id) {
    if (!id || !*id) return false;
    const size_t n = std::strlen(id);
    return n <= 128 && std::strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:-") == n;
}

bool hexValue(const char* text, size_t minimum) {
    if (!text) return false;
    const size_t n = std::strlen(text);
    return n >= minimum && n <= 64 && n % 2 == 0 && std::strspn(text, "0123456789abcdef") == n;
}

// The app parser rejects embedded NULs. Read each protocol field exactly once.
const cJSON* field(const cJSON* obj, const char* name) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, name);
    if (item) {
        for (auto* p = item->next; p; p = p->next)
            if (same(p->string, name)) return nullptr;
    }
    return item;
}

const char* text(const cJSON* obj, const char* name) {
    const auto* item = field(obj, name);
    return cJSON_IsString(item) ? item->valuestring : nullptr;
}

// Identical compact JSON to aamio-python pair.py. Validated inputs use
// only ASCII that needs no JSON escaping. A's key and number are first.
bool transcript(Byte* digest, const char* id, const char* a, const char* b,
                const char* numberA, const char* numberB = nullptr) {
    char input[384];
    const int n = numberB
        ? std::snprintf(input, sizeof(input), "[\"aamio-pair-v1\",\"code\",\"%s\",\"%s\",\"%s\",\"%s\",\"%s\"]",
                        id, a, b, numberA, numberB)
        : std::snprintf(input, sizeof(input), "[\"aamio-pair-v1\",\"commit\",\"%s\",\"%s\",\"%s\",\"%s\"]",
                        id, a, b, numberA);
    const bool ok = n > 0 && static_cast<size_t>(n) < sizeof(input) &&
        crypto_hash_sha256(digest, reinterpret_cast<const Byte*>(input), n) == 0;
    sodium_memzero(input, sizeof(input));
    return ok;
}

}  // namespace

void State::reset() {
    // All members are integral values or arrays. Zero is Idle with no pending write.
    static_assert(std::is_trivially_copyable<State>::value, "Pair state must contain no owning objects");
    sodium_memzero(this, sizeof(*this));
}

void State::end() {
    reset();
    phase_ = Phase::Over;
}

bool State::expired() const {
    return phase_ != Phase::Idle && nowMs() >= expires_;
}

bool State::start(const char* post, const char* ownKey, const char* peerKey, unsigned ttlSeconds) {
    if (phase_ != Phase::Idle || !ttlSeconds || ttlSeconds > 3600 || !validId(post) ||
        sodium_init() < 0 || !validKey(ownKey) || !validKey(peerKey) || same(ownKey, peerKey)) return false;
    std::memcpy(id_, post, std::strlen(post) + 1);
    std::memcpy(own_, ownKey, sizeof(own_));
    std::memcpy(peer_, peerKey, sizeof(peer_));
    expires_ = nowMs() + 1000LL * ttlSeconds;
    phase_ = Phase::Waiting;
    return true;
}

bool State::reveal(const char* number) {
    if (!hexValue(number, 32)) return false;
    if (phase_ != Phase::Joined) {
        if (!*theirs_) return false;
        if (same(theirs_, number)) return true;
        end();
        return false;
    }
    Byte hash[crypto_hash_sha256_BYTES];
    char expected[65];
    if (!transcript(hash, id_, peer_, own_, number) ||
        !sodium_bin2hex(expected, sizeof(expected), hash, sizeof(hash)) ||
        sodium_memcmp(expected, commit_, 64) != 0 ||
        !transcript(hash, id_, peer_, own_, number, mine_)) {
        end();
        return false;
    }
    unsigned value = 0;
    for (unsigned i = 0; i < 6; ++i) value = (value * 256U + hash[i]) % 1000000U;
    std::snprintf(code_, sizeof(code_), "%06u", value);
    sodium_memzero(hash, sizeof(hash));
    sodium_memzero(mine_, sizeof(mine_));
    std::memcpy(theirs_, number, std::strlen(number) + 1);
    phase_ = Phase::Code;
    return true;
}

bool State::take(const cJSON* object) {
    if (phase_ == Phase::Idle || phase_ == Phase::Over || phase_ == Phase::Agreed ||
        expired() || pending_ != Pending::None || !cJSON_IsObject(object)) return false;
    const auto* version = field(object, "v");
    if (!cJSON_IsNumber(version) || version->valuedouble != 1 || !same(text(object, "id"), id_)) return false;
    const char* step = text(object, "step");
    if (same(step, "commit")) {
        const auto* value = text(object, "commit");
        if (!hexValue(value, 64)) return false;
        if (phase_ == Phase::Waiting) {
            std::memcpy(commit_, value, sizeof(commit_));
            phase_ = Phase::Asked;
            return true;
        }
        if (same(commit_, value)) return true;
        end();
        return false;
    }
    if (phase_ == Phase::Waiting) return false;
    if (same(step, "no")) {
        end();
        return true;
    }
    if (same(step, "reveal")) return reveal(text(object, "number"));
    // A yes can arrive before the reveal. It cannot stand in for the reveal.
    // HTTPS only, so no media from via are bound on this device.
    if (same(step, "yes") && phase_ != Phase::Asked) {
        heardYes_ = true;
        if (phase_ == Phase::WaitYes) phase_ = Phase::Agreed;
        return true;
    }
    return false;
}

std::string State::prepare(const char* action, const char* code) {
    if (expired() || pending_ != Pending::None) return {};
    const char* step = nullptr;
    if (same(action, "join") && phase_ == Phase::Asked) {
        Byte raw[16];
        randombytes_buf(raw, sizeof(raw));
        sodium_bin2hex(mine_, sizeof(mine_), raw, sizeof(raw));
        sodium_memzero(raw, sizeof(raw));
        step = "number";
        pending_ = Pending::Join;
    } else if (same(action, "yes") && phase_ == Phase::Code && code &&
               std::strlen(code) == 6 && sodium_memcmp(code, code_, 6) == 0) {
        step = "yes";
        pending_ = Pending::Yes;
    } else if (same(action, "no") && (phase_ == Phase::Asked || phase_ == Phase::Joined || phase_ == Phase::Code)) {
        step = "no";
        pending_ = Pending::No;
    } else {
        return {};
    }
    std::string result = std::string("{\"v\":1,\"id\":\"") + id_ + "\",\"step\":\"" + step + "\"";
    if (pending_ == Pending::Join) result += std::string(",\"number\":\"") + mine_ + "\"";
    if (pending_ == Pending::Yes) result += ",\"via\":[]";
    result += "}";
    return result;
}

void State::sent(bool accepted) {
    const auto sent = pending_;
    if (sent == Pending::None) return;
    pending_ = Pending::None;
    if (!accepted || expired() || sent == Pending::No) {
        end();
        return;
    }
    if (sent == Pending::Join) phase_ = Phase::Joined;
    if (sent == Pending::Yes) phase_ = heardYes_ ? Phase::Agreed : Phase::WaitYes;
}

bool State::agreed() const {
    return phase_ == Phase::Agreed && !expired();
}

const char* State::status() const {
    if (expired()) return "over";
    switch (phase_) {
        case Phase::Idle: return "idle";
        case Phase::Waiting: return "waiting";
        case Phase::Asked: return "asked";
        case Phase::Joined: return "joined";
        case Phase::Code: return "code";
        case Phase::WaitYes: return "wait_yes";
        case Phase::Agreed: return "agreed";
        default: return "over";
    }
}

const char* State::digits() const {
    return !expired() && (phase_ == Phase::Code || phase_ == Phase::WaitYes) ? code_ : "";
}

}  // namespace adv::pair

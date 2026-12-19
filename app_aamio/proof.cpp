/*
 * SPDX-FileCopyrightText: 2026 AI SENSE AS
 * SPDX-License-Identifier: MIT
 */
#include "proof.h"
#include "services.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <cJSON.h>
#include <nvs.h>
#include <sodium.h>

namespace adv {
namespace {
constexpr char api[] = "https://api.verifyum.com/mcp";
constexpr char alphabet[] = "0123456789abcdefghjkmnpqrstvwxyz";
constexpr char badReply[] = "Invalid Verifyum reply. No proof confirmed.";
constexpr char noStorage[] = "Check local storage. Nothing was sent.";
constexpr char uncertain[] = "No confirmation. Retry this draft only.";
constexpr char viewer[] = ".verifyum.com/";
constexpr char hex[] = "0123456789abcdef";

bool finish(Result& out, bool ok, const char* detail, const char* text = nullptr) {
    out.ok = ok;
    std::memset(out.proofId, 0, sizeof out.proofId);
    out.proofPending = false;
    std::snprintf(out.detail, sizeof out.detail, "%s", detail);
    std::snprintf(out.text, sizeof out.text, "%s", text ? text : detail);
    return ok;
}

bool canonical(const char* id) {
    return id && id[0] >= '0' && id[0] <= '7' && std::strlen(id) == 26 &&
           std::strspn(id, alphabet) == 26;
}

bool space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
const cJSON* field(const cJSON* obj, const char* key) {
    return cJSON_IsObject(obj) ? cJSON_GetObjectItemCaseSensitive(obj, key) : nullptr;
}
const char* str(const cJSON* obj, const char* key) {
    return cJSON_GetStringValue(field(obj, key));
}
bool eq(const cJSON* obj, const char* key, const char* wanted) {
    const char* value = str(obj, key);
    return value && std::strcmp(value, wanted) == 0;
}
bool uniqueKeys(const cJSON* node) {
    if (!node) return false;
    for (auto* child = node->child; child; child = child->next) {
        if (!uniqueKeys(child)) return false;
        if (child->string) {
            for (auto* next = child->next; next; next = next->next)
                if (!std::strcmp(child->string, next->string)) return false;
        }
    }
    return true;
}

Json parse(const char* input) {
    // Bound cJSON recursion before parsing untrusted data on the worker stack.
    if (!input || std::strstr(input, "\\u0000")) return Json(nullptr, cJSON_Delete);
    int depth = 0;
    bool quoted = false;
    for (auto p = input; *p; ++p) {
        if (*p == '\\' && quoted && p[1]) { ++p; continue; }
        if (*p == '"') quoted = !quoted;
        if (quoted) continue;
        if ((*p == '{' || *p == '[') && ++depth > 10) return Json(nullptr, cJSON_Delete);
        if ((*p == '}' || *p == ']') && --depth < 0) return Json(nullptr, cJSON_Delete);
    }
    Json result(cJSON_ParseWithOpts(input, nullptr, true), cJSON_Delete);
    if (!cJSON_IsObject(result.get()) || !uniqueKeys(result.get())) result.reset();
    return result;
}

bool fetch(const char* url, Json& data, Result& out, const char* body = nullptr) {
    Response response;
    if (cancelled() || !request(body ? "POST" : "GET", url, body, response, 14000,
                             body ? "MCP-Protocol-Version" : nullptr, body ? "2025-11-25" : nullptr))
        return finish(out, false, "Check Wi-Fi and try again.");
    if (response.status != 200)
        return finish(out, false, response.status == 404 ? "Proof not found. Check the ID." :
                      response.status == 429 ? "Rate limit. Try again later." :
                      "Verifyum unavailable. Try later.");
    if (response.body.find('\0') != std::string::npos)
        return finish(out, false, badReply);
    data = parse(response.body.c_str());
    return data || finish(out, false, badReply);
}

bool call(int number, const char* tool, const char* args, Json& data, Result& out) {
    char body[350];
    int len = std::snprintf(body, sizeof body,
        R"({"jsonrpc":"2.0","id":%d,"method":"tools/call","params":{"name":"%s","arguments":%s}})",
        number, tool, args);
    if (len <= 0 || len >= static_cast<int>(sizeof body)) return finish(out, false, badReply);
    Json envelope(nullptr, cJSON_Delete);
    if (!fetch(api, envelope, out, body)) return false;
    auto root = envelope.get();
    auto result = field(root, "result");
    auto error = field(result, "isError");
    auto content = field(result, "content");
    auto text = cJSON_IsArray(content) ? str(cJSON_GetArrayItem(content, 0), "text") : nullptr;
    if (!eq(root, "jsonrpc", "2.0") || cJSON_GetNumberValue(field(root, "id")) != number ||
        field(root, "error") || (error && !cJSON_IsFalse(error)) || !text)
        return finish(out, false, badReply);
    data = parse(text);
    auto flag = field(data.get(), "tool_error");
    if (!data || field(data.get(), "error") || (flag && !cJSON_IsFalse(flag)))
        return finish(out, false, badReply);
    return true;
}

bool pendingState(const cJSON* data) {
    return eq(data, "status", "queued") || eq(data, "status", "submitted");
}

bool state(const cJSON* data) {
    return eq(data, "network", "mainnet-beta") && canonical(str(data, "proof_id")) &&
           (pendingState(data) || eq(data, "status", "finalized") || eq(data, "status", "failed"));
}

// Only render a validated UTC time. Missing block times are allowed.
bool validStamp(const char* s) {
    if (!s || std::strlen(s) != 20) return false;
    for (int i = 0; i < 20; ++i) {
        const char c = "0000-00-00T00:00:00Z"[i];
        if (c == '0' ? (s[i] < '0' || s[i] > '9') : s[i] != c) return false;
    }
    auto two = [&](int i) { return (s[i] - '0') * 10 + s[i + 1] - '0'; };
    const int y = two(0) * 100 + two(2), m = two(5), d = two(8);
    constexpr int days[] = {0,31,28,31,30,31,30,31,31,30,31,30,31};
    const bool leap = y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
    return y && m && m <= 12 && d && d <= days[m] + (m == 2 && leap) &&
           two(11) < 24 && two(14) < 60 && two(17) < 60;
}

// Match the service verdict to its public Solana memo. This is a hosted
// verification, not a second, independent Solana RPC check.
void verify(const char* id, const char* expectedDigest, Result& out) {
    char args[48];
    std::snprintf(args, sizeof args, R"({"proof_id":"%.26s"})", id);
    progress("Looking up proof");
    Json data(nullptr, cJSON_Delete);
    if (!call(2, "verifyum_get_proof", args, data, out)) return;
    if (!state(data.get()) || !eq(data.get(), "proof_id", id) ||
        (expectedDigest && field(data.get(), "commitment") && !eq(data.get(), "commitment", expectedDigest))) {
        finish(out, false, badReply);
        return;
    }
    if (!eq(data.get(), "status", "finalized")) {
        const bool pending = pendingState(data.get());
        finish(out, false, pending ? "Pending. Check again later." : "Proof failed.");
        if (pending) {
            std::memcpy(out.proofId, id, sizeof out.proofId);
            out.proofPending = true;
        }
        return;
    }
    char tx[129];
    const char* signature = str(data.get(), "transaction_signature");
    if (!signature || !*signature || std::strlen(signature) >= sizeof tx) {
        finish(out, false, badReply);
        return;
    }
    std::strcpy(tx, signature);
    data.reset();

    progress("Checking signature");
    if (!call(3, "verifyum_verify_public_proof", args, data, out)) return;
    if (!eq(data.get(), "proof_id", id)) {
        finish(out, false, badReply);
        return;
    }
    if (!eq(data.get(), "verdict", "valid")) {
        finish(out, false, eq(data.get(), "verdict", "invalid") ? "Invalid proof." :
               eq(data.get(), "verdict", "incomplete") ? "Incomplete. Check later." : badReply);
        return;
    }
    const auto checks = field(data.get(), "checks");
    const auto expect = field(field(data.get(), "chain_check"), "expect");
    const double slot = cJSON_GetNumberValue(field(expect, "slot"));
    const char* memo = str(expect, "memo");
    char expectedMemo[144];
    if (!eq(data.get(), "signature_state", "valid") || !cJSON_IsArray(checks) || !checks->child ||
        !(slot >= 0 && slot <= 9007199254740991.0 && slot == static_cast<uint64_t>(slot)) ||
        !memo || std::strlen(memo) >= sizeof expectedMemo) {
        finish(out, false, badReply);
        return;
    }
    for (auto check = checks->child; check; check = check->next) {
        if (!cJSON_IsTrue(field(check, "ok"))) {
            finish(out, false, "Verifyum check failed.");
            return;
        }
    }
    std::strcpy(expectedMemo, memo);
    data.reset();

    progress("Matching public proof");
    char url[88];
    proofUrl(id, url);
    std::strcat(url, ".well-known/verifyum.json");
    if (!fetch(url, data, out)) return;
    const auto anchor = field(data.get(), "anchor");
    const char* digest = str(data.get(), "commitment");
    if (!eq(data.get(), "proof_id", id) || !eq(data.get(), "protocol", "verifyum") ||
        cJSON_GetNumberValue(field(data.get(), "version")) != 2 ||
        !eq(anchor, "network", "mainnet-beta") || !eq(anchor, "provider", "solana") ||
        !eq(anchor, "status", "finalized") || !eq(anchor, "transaction_signature", tx) ||
        cJSON_GetNumberValue(field(anchor, "slot")) != slot || !eq(anchor, "memo", expectedMemo) ||
        !digest || std::strncmp(digest, "sha256:", 7) || std::strlen(digest) != 71 ||
        std::strspn(digest + 7, hex) != 64) {
        finish(out, false, badReply);
        return;
    }
    char bound[144];
    std::snprintf(bound, sizeof bound, "verifyum:v2:id=%.26s;alg=sha256;commitment=%.64s", id, digest + 7);
    if (std::strcmp(bound, expectedMemo) || (expectedDigest && std::strcmp(expectedDigest, digest))) {
        finish(out, false, "Proof fingerprint mismatch.");
        return;
    }
    char stamp[25] = {};
    auto time = field(anchor, "block_time");
    if (time && !cJSON_IsNull(time)) {
        if (!validStamp(cJSON_GetStringValue(time))) {
            finish(out, false, badReply);
            return;
        }
        std::memcpy(stamp, cJSON_GetStringValue(time), 19);
        stamp[10] = ' ';
        std::strcpy(stamp + 19, " UTC");
    }
    finish(out, true, expectedDigest ? "Saved proof matches." : "Valid public proof.");
    std::memcpy(out.proofId, id, sizeof out.proofId);
    std::snprintf(out.text, sizeof out.text, "%s\n%s%s%s\n%s", out.detail, stamp, stamp[0] ? "\n" : "",
                  "Solana mainnet", id);
}

// The record stores only the nonce and digest needed to match identical
// message bytes. No plaintext or unsalted message hash is written to NVS.
struct Record {
    unsigned char nonce[32];
    unsigned char digest[32];
};
enum : unsigned char { empty, draft, submitting };
struct Storage {
    unsigned char version = 1, phase = empty;
    Record pending = {}, latest = {};
    unsigned char key[16] = {};
    char id[27] = {};
    ~Storage() { sodium_memzero(this, sizeof *this); }
};
static_assert(sizeof(Storage) == 173, "Keep the NVS representation byte aligned");

constexpr char storageName[] = "aamio_proof";
constexpr char storageKey[] = "records";
std::atomic_flag writing = ATOMIC_FLAG_INIT;
struct Lock {
    bool acquired = !writing.test_and_set(std::memory_order_acquire);
    ~Lock() { if (acquired) writing.clear(std::memory_order_release); }
};

bool readStore(Storage& s, bool allowEmpty = false) {
    nvs_handle_t handle;
    esp_err_t rc = nvs_open(storageName, NVS_READONLY, &handle);
    if (rc == ESP_ERR_NVS_NOT_FOUND) return allowEmpty;
    if (rc != ESP_OK) return false;
    size_t n = sizeof s;
    rc = nvs_get_blob(handle, storageKey, &s, &n);
    nvs_close(handle);
    if (rc == ESP_ERR_NVS_NOT_FOUND) return allowEmpty;
    return rc == ESP_OK && n == sizeof s && s.version == 1 && s.phase <= submitting &&
           s.id[26] == '\0' && (!s.id[0] || canonical(s.id));
}

// One atomic key transition, including the request key on both sides of a
// connection loss. Never erase a namespace or reinitialize the NVS partition.
bool writeStore(const Storage& s) {
    nvs_handle_t handle;
    if (nvs_open(storageName, NVS_READWRITE, &handle) != ESP_OK) return false;
    bool ok = nvs_set_blob(handle, storageKey, &s, sizeof s) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    Storage saved;
    return ok && readStore(saved) && sodium_memcmp(&s, &saved, sizeof s) == 0;
}

bool commitment(const char* message, const unsigned char* salt, unsigned char* result) {
    if (!message || !message[0] || sodium_init() < 0) return false;
    size_t bytes = std::strlen(message);
    if (bytes > 4096) return false;
    unsigned char fileHash[32];
    crypto_hash_sha256(fileHash, reinterpret_cast<const unsigned char*>(message), bytes);
    char digest[65], nonce[44];
    sodium_bin2hex(digest, sizeof digest, fileHash, sizeof fileHash);
    sodium_bin2base64(nonce, sizeof nonce, salt, 32, sodium_base64_VARIANT_URLSAFE_NO_PADDING);
    // verifyum 1.4.1 commitment_for, canonical field order and decimal size string.
    char canonicalManifest[284];
    const int n = std::snprintf(canonicalManifest, sizeof canonicalManifest,
        "verifyum:commitment:v2\n"
        R"({"file":{"hash":{"algorithm":"sha256","value":"%s"},"size":"%u"},"nonce":"%s","protocol":"verifyum","version":2})",
        digest, static_cast<unsigned>(bytes), nonce);
    const bool ok = n > 0 && n < static_cast<int>(sizeof canonicalManifest) &&
        crypto_hash_sha256(result, reinterpret_cast<const unsigned char*>(canonicalManifest), n) == 0;
    sodium_memzero(canonicalManifest, sizeof canonicalManifest);
    sodium_memzero(fileHash, sizeof fileHash);
    sodium_memzero(nonce, sizeof nonce);
    sodium_memzero(digest, sizeof digest);
    return ok;
}

bool matches(const Record& record, const char* text) {
    unsigned char digest[32];
    return commitment(text, record.nonce, digest) && sodium_memcmp(record.digest, digest, sizeof digest) == 0;
}

void printableDigest(const Record& record, char* output) {
    std::memcpy(output, "sha256:", 7);
    sodium_bin2hex(output + 7, 65, record.digest, sizeof record.digest);
}

void clearPending(Storage& s) {
    s.phase = empty;
    sodium_memzero(&s.pending, sizeof s.pending);
    sodium_memzero(s.key, sizeof s.key);
}
}  // namespace

bool proofId(const char* input, char* id) {
    if (!input || !id) return false;
    while (space(*input)) ++input;
    size_t n = std::strlen(input);
    while (n && space(input[n - 1])) --n;
    if (n != 26 && n != 47 && n != 48) return false;
    char value[49] = {};
    for (size_t i = 0; i < n; ++i) {
        char c = input[i];
        value[i] = (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
    }
    if (n != 26) {
        if (std::strncmp(value, "https://", 8) || std::strncmp(value + 34, viewer, n - 34)) return false;
        std::memmove(value, value + 8, 26);
        value[26] = 0;
    }
    if (!canonical(value)) return false;
    std::memcpy(id, value, 27);
    return true;
}

bool proofUrl(const char* input, char* url) {
    char id[27];
    if (!url || !proofId(input, id)) return false;
    std::snprintf(url, 49, "https://%s%s", id, viewer);
    return true;
}

void checkProof(const char* input, Result& out) {
    char id[27];
    if (proofId(input, id)) verify(id, nullptr, out);
    else finish(out, false, "Enter a Verifyum ID or viewer URL.");
}

bool saveDraft(const char* message, Result& out) {
    Lock lock;
    Storage s;
    if (!lock.acquired || !readStore(s, true) || sodium_init() < 0)
        return finish(out, false, noStorage);
    if (s.phase != empty) {
        if (matches(s.pending, message))
            return finish(out, true, s.phase == draft ? "Draft already saved." : uncertain);
        return finish(out, false, s.phase == draft ? "Another draft is saved. Review it first." :
                       "Finish the pending submission first.");
    }
    if (s.id[0] && matches(s.latest, message)) return finish(out, false, "Already submitted. Check saved proof.");
    randombytes_buf(s.pending.nonce, sizeof s.pending.nonce);
    randombytes_buf(s.key, sizeof s.key);
    if (!commitment(message, s.pending.nonce, s.pending.digest)) return finish(out, false, "Choose a saved message.");
    s.phase = draft;
    if (!writeStore(s)) return finish(out, false, noStorage);
    return finish(out, true, "Private draft saved. Nothing sent.");
}

bool hasDraft(const char* message) {
    Storage s;
    return readStore(s) && s.phase != empty && (!message || matches(s.pending, message));
}

bool draftUncertain() {
    Storage s;
    return readStore(s) && s.phase == submitting;
}

bool discardDraft() {
    Lock lock;
    Storage s;
    if (!lock.acquired || !readStore(s) || s.phase != draft) return false;
    clearPending(s);
    return writeStore(s);
}

bool lastProof(char* id) {
    Storage s;
    if (!id || !readStore(s) || !s.id[0]) return false;
    std::memcpy(id, s.id, sizeof s.id);
    return true;
}

bool lastProofMatches(const char* message) {
    Storage s;
    return readStore(s) && s.id[0] && matches(s.latest, message);
}

void checkSavedProof(Result& out) {
    Storage s;
    if (!readStore(s) || !s.id[0]) {
        finish(out, false, "No saved proof. Enter a public ID.");
        return;
    }
    char expected[72];
    printableDigest(s.latest, expected);
    verify(s.id, expected, out);
}

void anchorProof(const char* message, Result& out) {
    Lock lock;
    Storage s;
    if (!lock.acquired || !readStore(s) || s.phase == empty || !matches(s.pending, message)) {
        finish(out, false, "Select the original draft message.");
        return;
    }
    progress("Checking Verifyum");
    Json data(nullptr, cJSON_Delete);
    if (!fetch("https://api.verifyum.com/health", data, out)) return;
    if (!eq(data.get(), "network", "mainnet-beta") || !eq(data.get(), "anchoring", "enabled") ||
        !eq(data.get(), "access", "public") || (field(data.get(), "status") && !eq(data.get(), "status", "ok"))) {
        finish(out, false, "Public anchoring unavailable.");
        return;
    }
    data.reset();
    if (cancelled()) {
        finish(out, false, "Cancelled. Kept your draft.");
        return;
    }
    if (s.phase == draft) {
        s.phase = submitting;
        if (!writeStore(s)) { finish(out, false, noStorage); return; }
    }
    progress("Submitting fingerprint");
    char digest[72], key[33], args[164];
    printableDigest(s.pending, digest);
    sodium_bin2hex(key, sizeof key, s.key, sizeof s.key);
    std::snprintf(args, sizeof args, R"({"commitment":"%s","idempotency_key":"%s"})", digest, key);
    const bool accepted = call(1, "verifyum_anchor_commitment", args, data, out);
    sodium_memzero(key, sizeof key);
    sodium_memzero(args, sizeof args);
    if (!accepted || !state(data.get()) ||
        (field(data.get(), "commitment") && !eq(data.get(), "commitment", digest))) {
        finish(out, false, uncertain);
        return;
    }
    std::memcpy(s.id, str(data.get(), "proof_id"), sizeof s.id);
    s.latest = s.pending;
    clearPending(s);
    if (!writeStore(s)) {
        finish(out, false, "Save failed. Write down this ID.");
    } else if (eq(data.get(), "status", "failed")) {
        finish(out, false, "Proof failed. Check the ID.");
    } else {
        finish(out, true, "Submitted. Check saved proof.");
    }
    // A storage failure can leave the previous submission in the local slot.
    std::memcpy(out.proofId, s.id, sizeof out.proofId);
    out.proofPending = pendingState(data.get());
    std::snprintf(out.text, sizeof out.text, "%s\n%s", out.detail, s.id);
}
}  // namespace adv

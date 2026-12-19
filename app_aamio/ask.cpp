/*
 * SPDX-FileCopyrightText: 2026 AI SENSE AS
 * SPDX-License-Identifier: MIT
 */
#include "services.h"
#include "inbox.h"

#include <cJSON.h>
#include <sodium.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>

namespace adv {
namespace {

using std::string;
using Byte = unsigned char;
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
using Clock = std::chrono::steady_clock;

constexpr char host[] = "https://aamio.at/";
constexpr char boardHost[] = "https://board.aamio.at/";
constexpr char bot[] = "c9SEgoW_KLVieOJLNSzY22jaGNDH0q5Wgnwohv3UJ3c";
constexpr int b64Variant = sodium_base64_VARIANT_URLSAFE_NO_PADDING;
constexpr char alphabet[] = "abcdefghijklmnopqrstuvwxyz234567";

bool same(const char* a, const char* b) { return a && b && std::strcmp(a, b) == 0; }

bool hasText(const char* s) {
    return s && s[std::strspn(s, " \t\r\n")] != '\0';
}

// The worker has a small stack. Bound JSON depth and allocation count before
// handing any server response, encrypted body or decoded message to cJSON.
Json parse(const char* s) {
    Json result(nullptr, cJSON_Delete);
    if (!s || std::strstr(s, "\\u0000")) return result;
    int depth = 0, entries = 0;
    bool quoted = false;
    for (const char* p = s; *p; ++p) {
        if (quoted && *p == '\\') {
            if (!*++p) return result;
        } else if (*p == '"') {
            quoted = !quoted;
        } else if (!quoted) {
            if ((*p == '{' || *p == '[') && ++depth > 10) return result;
            if ((*p == '}' || *p == ']') && --depth < 0) return result;
            if ((*p == ',' || *p == ':') && ++entries > 440) return result;
        }
    }
    if (!depth && !quoted) result.reset(cJSON_ParseWithOpts(s, nullptr, 1));
    return result;
}

Json consume(Response& r) {
    auto parsed = r.body.find('\0') == string::npos ? parse(r.body.c_str()) : parse(nullptr);
    string().swap(r.body);
    return parsed;
}

const cJSON* field(const cJSON* obj, const char* name) {
    if (!cJSON_IsObject(obj)) return nullptr;
    const auto* first = cJSON_GetObjectItemCaseSensitive(obj, name);
    if (first) {
        for (auto* p = first->next; p; p = p->next) {
            if (same(p->string, name)) return nullptr;
        }
    }
    return first;
}

const char* str(const cJSON* obj, const char* name) {
    auto* item = field(obj, name);
    return cJSON_IsString(item) ? item->valuestring : "";
}

int number(const cJSON* obj, const char* name) {
    auto* n = field(obj, name);
    return cJSON_IsNumber(n) && n->valueint == n->valuedouble ? n->valueint : -1;
}

bool validId(const char* value) {
    const auto n = std::strlen(value);
    return n && n <= 64 && n == std::strspn(value,
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
}

string quote(const char* s) {
    Json data(cJSON_CreateString(s), cJSON_Delete);
    if (!data) return {};
    char* result = cJSON_PrintUnformatted(data.get());
    if (!result) return {};
    string quoted(result);
    cJSON_free(result);
    return quoted;
}

void display(char* dst, size_t capacity, const char* src) {
    size_t n = std::min(std::strlen(src), capacity - 1);
    while (n && (static_cast<Byte>(src[n]) & 0xc0) == 0x80) --n;
    for (size_t i = 0; i < n; ++i) {
        Byte c = src[i];
        dst[i] = (c < 32 && c != '\n') || c == 127 ? ' ' : src[i];
    }
    dst[n] = '\0';
}

void fail(Result& out, const char* info, const char* hint) {
    out.ok = false;
    display(out.detail, sizeof(out.detail), info);
    display(out.text, sizeof(out.text), hint);
}

string hex(const Byte* bytes, size_t size) {
    string value(2 * size + 1, '\0');
    sodium_bin2hex(&value[0], value.size(), bytes, size);
    value.pop_back();
    return value;
}

string digest(const char* data) {
    Byte hash[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(hash, reinterpret_cast<const Byte*>(data), std::strlen(data));
    return hex(hash, sizeof(hash));
}

string b64(const Byte* data, size_t size) {
    string value(sodium_base64_ENCODED_LEN(size, b64Variant), '\0');
    sodium_bin2base64(&value[0], value.size(), data, size, b64Variant);
    value.pop_back();
    return value;
}

bool decode(const char* input, Byte* output, size_t n) {
    size_t got = 0;
    return std::strlen(input) + 1 == sodium_base64_ENCODED_LEN(n, b64Variant)
        && sodium_base642bin(output, n, input, std::strlen(input), nullptr, &got, nullptr, b64Variant) == 0
        && got == n;
}

string prefix(const Byte* pk) {
    Byte hash[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(hash, pk, crypto_sign_PUBLICKEYBYTES);
    return hex(hash, 4);
}

string writeAddress(const char* readKey) {
    Byte hash[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(hash, reinterpret_cast<const Byte*>(readKey), std::strlen(readKey));
    string address;
    unsigned buf = 0, bits = 0;
    for (Byte b : hash) {
        buf = (buf << 8) | b;
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            address.push_back(alphabet[(buf >> bits) & 31]);
            if (address.size() == 20) return address;
        }
    }
    return {};
}

struct Session {
    Byte signing[crypto_sign_SECRETKEYBYTES]{};
    Byte boxKey[crypto_box_SECRETKEYBYTES]{};
    Byte partner[crypto_sign_PUBLICKEYBYTES]{};
    Byte partnerBox[crypto_box_PUBLICKEYBYTES]{};
    char readKey[27]{};
    string publicKey, ownPrefix, contact, inbox, post, door, questionId, sentDigest;
    int cursor = 0;
    Clock::time_point deadline = Clock::now() + std::chrono::seconds(120);

    ~Session() {
        sodium_memzero(signing, sizeof(signing));
        sodium_memzero(boxKey, sizeof(boxKey));
        sodium_memzero(readKey, sizeof(readKey));
    }

    bool setPeer(const char* target) {
        if (!target || !decode(target, partner, sizeof(partner)) ||
            b64(partner, sizeof(partner)) != target ||
            crypto_sign_ed25519_pk_to_curve25519(partnerBox, partner) != 0) return false;
        contact = target;
        return true;
    }

    bool start(const char* target) {
        Byte pk[crypto_sign_PUBLICKEYBYTES], id[16];
        if (sodium_init() < 0 || (target && !setPeer(target)) || crypto_sign_keypair(pk, signing) != 0 ||
            crypto_sign_ed25519_sk_to_curve25519(boxKey, signing) != 0) return false;
        publicKey = b64(pk, sizeof(pk));
        ownPrefix = prefix(pk);
        for (size_t i = 0; i != sizeof(readKey)-1; ++i) readKey[i] = alphabet[randombytes_uniform(32)];
        inbox = writeAddress(readKey);
        randombytes_buf(id, sizeof(id));
        id[6] = (id[6] & 15) | 64;
        id[8] = (id[8] & 63) | 128;
        questionId = hex(id, sizeof(id));
        return !inbox.empty();
    }

    string sign(const string& input) const {
        Byte signature[crypto_sign_BYTES];
        if (crypto_sign_detached(signature, nullptr, reinterpret_cast<const Byte*>(input.data()),
                                 input.size(), signing) != 0) return {};
        return b64(signature, sizeof(signature));
    }

    string seal(const char* message, bool isAsk = true, const char* replyHash = nullptr) const {
        string text = quote(message);
        if (text.empty()) return {};
        string clear = "{\"text\":" + text + ",\"reply_to\":\"" + inbox + "\"";
        sodium_memzero(&text[0], text.size());
        if (isAsk) clear += ",\"data\":{\"ollama\":{\"v\":1,\"kind\":\"ask\",\"id\":\"" + questionId + "\"}}";
        else if (replyHash) clear += string(",\"re\":\"") + replyHash + "\"";
        clear += "}";
        Byte nonce[crypto_box_NONCEBYTES];
        randombytes_buf(nonce, sizeof(nonce));
        size_t n = clear.size() + crypto_box_MACBYTES;
        std::unique_ptr<Byte[]> encrypted(new (std::nothrow) Byte[n]);
        if (!encrypted || crypto_box_easy(encrypted.get(), reinterpret_cast<const Byte*>(clear.data()),
                                          clear.size(), nonce, partnerBox, boxKey) != 0) return {};
        sodium_memzero(&clear[0], clear.size());
        return "{\"e2ee\":\"nacl.box.v1\",\"to\":\"" + prefix(partner) +
            "\",\"nonce\":\"" + b64(nonce, sizeof(nonce)) + "\",\"ct\":\"" + b64(encrypted.get(), n) + "\"}";
    }

    Json open(const cJSON* record) const {
        Json none(nullptr, cJSON_Delete);
        if (str(record, "from") != contact) return none;
        const char* body = str(record, "body");
        if (!*body || std::strlen(body) > 4800) return none;
        string hash = digest(body);
        Byte signature[crypto_sign_BYTES];
        if (hash != str(record, "sha256") || !decode(str(record, "sig"), signature, sizeof(signature))) return none;
        string input = "aamio-v1\n" + inbox + "\n" + hash;
        if (crypto_sign_verify_detached(signature, reinterpret_cast<const Byte*>(input.data()),
                                         input.size(), partner) != 0) return none;
        auto env = parse(body);
        Byte nonce[crypto_box_NONCEBYTES];
        if (!same(str(env.get(), "e2ee"), "nacl.box.v1") || ownPrefix != str(env.get(), "to") ||
            !decode(str(env.get(), "nonce"), nonce, sizeof(nonce))) return none;
        const char* ct = str(env.get(), "ct");
        const size_t n = std::strlen(ct) * 3 / 4;
        if (n <= crypto_box_MACBYTES || n > 3500) return none;
        std::unique_ptr<Byte[]> buffer(new (std::nothrow) Byte[n]);
        if (!buffer || !decode(ct, buffer.get(), n)) return none;
        env.reset();
        if (crypto_box_open_easy(buffer.get(), buffer.get(), n, nonce, partnerBox, boxKey) != 0) return none;
        buffer[n - crypto_box_MACBYTES] = 0;
        auto result = std::memchr(buffer.get(), 0, n - crypto_box_MACBYTES)
            ? parse(nullptr) : parse(reinterpret_cast<char*>(buffer.get()));
        sodium_memzero(buffer.get(), n);
        return result;
    }
};

// Follow the standard aamio sender gate rules. Work covers the exact signed
// envelope or public post. A cancellation or expiry stops before the POST.
int gateBits(const cJSON* rules) {
    if (!cJSON_IsObject(rules)) return -1;
    for (auto* group = rules->child; group; group = group->next) {
        if (!same(group->string, "require") && !same(group->string, "advise")) return -1;
        if (field(rules, group->string) != group || !cJSON_IsObject(group)) return -1;
    }
    const cJSON* required = field(rules, "require");
    for (auto* p = required ? required->child : nullptr; p; p = p->next) {
        if (!same(p->string, "pow") && !same(p->string, "per_key") && !same(p->string, "write_until")) return -1;
        if (field(required, p->string) != p) return -1;
    }
    const auto* work = field(required, "pow");
    if (work) {
        int bits = number(work, "bits");
        return bits <= 32 ? bits : -1;
    }
    int advice = number(field(field(rules, "advise"), "pow"), "bits");
    return advice > 0 && advice <= 18 ? advice : 0;
}

bool workFor(const Session& session, int bits, const string& body, string& work) {
    if (bits == 0) return !cancelled() && Clock::now() < session.deadline;
    if (bits < 1 || bits > 32) return false;
    string input = session.door.empty() ? "aamio-board-pow-v1\n" : "aamio-pow-v1\n" + session.door + "\n";
    input += session.publicKey + "\n" + digest(body.c_str()) + "\n";
    size_t base = input.size();
    input.resize(base + 12);
    for (unsigned i = 0; i < 0xffffffffU; ++i) {
        if ((i & 1023) == 0 && (Clock::now() >= session.deadline || cancelled() || !waitMs(1))) return false;
        int n = std::snprintf(&input[base], 12, "%u", i);
        Byte hash[crypto_hash_sha256_BYTES];
        if (n < 1 || n > 10 || crypto_hash_sha256(hash, reinterpret_cast<const Byte*>(input.data()), base + n) != 0)
            return false;
        uint32_t first = (uint32_t(hash[0]) << 24) | (uint32_t(hash[1]) << 16) |
                         (uint32_t(hash[2]) << 8) | hash[3];
        if ((first >> (32 - bits)) == 0) {
            work.assign(input.data() + base, n);
            return !cancelled() && Clock::now() < session.deadline;
        }
    }
    return false;
}

bool publish(Session& session, const string& body, int bits, Response& reply, bool direct = false) {
    const bool poke = session.door.empty();
    const string name = poke ? session.publicKey : session.door;
    string signature = session.sign((poke ? "aamio-board-v1\n" : "aamio-v1\n") + name + "\n" + digest(body.c_str()));
    string work;
    if (signature.empty() || !workFor(session, bits, body, work)) return false;
    const string url = poke ? boardHost : host + session.door;
    progress(poke ? "Posting contact" : direct ? "Sending sealed text" : "Sending question");
    // One POST only. Even a lost response can mean it arrived.
    if (!request("POST", url.c_str(), body.c_str(), reply, 14000, "X-Key", session.publicKey.c_str(),
                 "X-Sig", signature.c_str(), bits ? "X-Work" : nullptr, bits ? work.c_str() : nullptr))
        reply.status = 0;
    return true;
}

void cleanup(const Session& s, Result& out) {
    if (cancelled()) return;
    Response reply;
    bool left = false;
    auto gone = [](int status) { return status == 200 || status == 204 || status == 404 || status == 410; };
    if (!s.post.empty()) {
        const string goneBody = "{\"at\":" + std::to_string(std::time(nullptr)) + "}";
        const string sig = s.sign("aamio-board-delete-v1\n" + s.post + "\n" + digest(goneBody.c_str()));
        left = sig.empty() || !request("DELETE", (boardHost + s.post).c_str(), goneBody.c_str(), reply, 6500,
                                       "X-Sig", sig.c_str()) || !gone(reply.status);
    }
    reply = {};
    if (!request("DELETE", (host + s.inbox).c_str(), nullptr, reply, 6500, "X-Read", s.readKey) ||
        !gone(reply.status)) left = true;
    if (left && out.ok) {
        display(out.detail, sizeof(out.detail), "Reply. Contact expires");
    }
}

bool accept(Session& s, const cJSON* message, Result& out) {
    auto body = s.open(message);
    auto* spec = field(field(body.get(), "data"), "ollama");
    if (number(spec, "v") != 1) return false;
    const char* kind = str(spec, "kind");
    if (s.door.empty()) {
        const char* door = str(body.get(), "reply_to");
        if (!same(kind, "hello") || s.post != str(body.get(), "post") ||
            std::strlen(door) != 20 || std::strspn(door, alphabet) != 20) return false;
        s.door = door;
        return true;
    }
    const char* answer = str(body.get(), "text");
    if (s.questionId != str(spec, "id") || s.sentDigest != str(body.get(), "re") ||
        (!same(kind, "answer") && !same(kind, "error")) || !hasText(answer)) return false;
    if (same(kind, "error")) {
        fail(out, "Model reply", answer);
    } else {
        out.ok = true;
        display(out.detail, sizeof(out.detail), std::strlen(answer) < sizeof(out.text) ? "AI reply" : "AI reply (shortened)");
        display(out.text, sizeof(out.text), answer);
        out.textChanged = std::strcmp(out.text, answer) != 0;
    }
    return true;
}

bool waitReply(Session& s, Result& out) {
    const bool before = s.door.empty();
    progress(before ? "Waiting for contact" : "Waiting for reply");
    int failures = 0;
    while (!cancelled() && Clock::now() < s.deadline) {
        Response reply;
        string url = host + s.inbox + "/after/" + std::to_string(s.cursor) + "/wait/6";
        bool got = request("GET", url.c_str(), nullptr, reply, 12000,
                           "X-Read", s.readKey, "X-Limit", "1", "X-Max-Bytes", "5600");
        if (got && (reply.status == 404 || reply.status == 410 || reply.status == 429)) break;
        if (got && reply.status == 200) {
            auto data = consume(reply);
            auto* messages = field(data.get(), "messages");
            if (!cJSON_IsArray(messages)) break;
            failures = 0;
            for (auto* row = messages->child; row; row = row->next) {
                int seq = number(row, "seq");
                if (seq <= s.cursor) continue;
                s.cursor = seq;
                if (accept(s, row, out)) return true;
            }
        } else if (++failures >= 3) break;
        if (!waitMs(failures ? 1400 : 350)) break;
    }
    fail(out, before ? "No contact" : "No reply",
         before ? "Question not sent. Check Wi-Fi and try again." :
                  "The model may have your question. Sending again could run it twice.");
    return false;
}

bool contactModel(Session& s, Result& out) {
    progress("Checking board");
    Response reply;
    if (!request("GET", "https://board.aamio.at/.well-known/aamio-board.json", nullptr, reply)
        || reply.status != 200) {
        fail(out, "Board unavailable", "No question sent. Check Wi-Fi or try later.");
        return false;
    }
    auto descriptor = consume(reply);
    if (!cJSON_IsObject(descriptor.get())) {
        fail(out, "Board unavailable", "No question sent. Try again later.");
        return false;
    }
    int advice = number(field(descriptor.get(), "work"), "advise_bits");
    descriptor.reset();
    const string tag = "poke." + prefix(s.partner);
    const string post = "{\"kind\":\"need\",\"title\":\"Poke\",\"text\":\"A question for the model you answer with."
                        " Please say where to ask.\",\"tags\":[\"" + tag + "\"],\"w\":\"" + s.inbox + "\",\"ttl\":600}";
    progress("Preparing contact");
    if (!publish(s, post, advice > 0 && advice <= 18 ? advice : 0, reply)) {
        fail(out, "Contact stopped", "No question sent. Try again later.");
        return false;
    }
    if (reply.status == 0 || reply.status >= 500) {
        // Only this one request used the ephemeral public key. Look up the
        // original contact when the response was lost. Never post a second one.
        string filter = "{\"key\":\"" + s.publicKey + "\",\"tags\":[\"" + tag + "\"]}";
        if (!cancelled() && request("POST", "https://board.aamio.at/find", filter.c_str(), reply)
            && reply.status == 200) {
            auto page = consume(reply);
            auto* posts = field(page.get(), "posts");
            if (cJSON_IsArray(posts)) {
                for (auto* p = posts->child; p; p = p->next) {
                    if (s.inbox == str(p, "w") && validId(str(p, "id"))) {
                        s.post = str(p, "id");
                        break;
                    }
                }
            }
        }
    } else if (reply.status == 200 || reply.status == 201) {
        auto row = consume(reply);
        if (validId(str(row.get(), "id"))) s.post = str(row.get(), "id");
    }
    if (s.post.empty()) {
        fail(out, "No contact", "No question sent. A public contact request may remain for 10 minutes.");
        return false;
    }
    return true;
}

void exchange(Session& s, const char* question, Result& out) {
    if (!contactModel(s, out) || !waitReply(s, out)) return;
    progress("Checking inbox");
    Response reply;
    if (!request("GET", (host + s.door + "/gate").c_str(), nullptr, reply) || reply.status != 200) {
        fail(out, "Inbox unavailable", "Question not sent. Try again later.");
        return;
    }
    auto gate = consume(reply);
    int bits = gateBits(gate.get());
    gate.reset();
    if (bits < 0) {
        fail(out, "New inbox rules", "Question not sent. Check for an app update.");
        return;
    }
    progress("Sealing question");
    string sealed = s.seal(question);
    if (sealed.empty() || !publish(s, sealed, bits, reply)) {
        fail(out, "Send stopped", "Question not sent. Check the connection and try again.");
        return;
    }
    if (reply.status != 201 && reply.status > 0 && reply.status < 500) {
        fail(out, "Question declined", "The inbox did not accept this question. Try again later.");
        return;
    }
    s.sentDigest = digest(sealed.c_str());
    string().swap(sealed);
    reply = {};
    waitReply(s, out);
}

void runQuestion(const char* question, Result& out, const char* target) {
    if (!hasText(question) || std::strlen(question) > 512) {
        fail(out, "Check question", "Type a question up to 512 bytes long.");
        return;
    }
    Session s;
    if (!s.start(target)) {
        fail(out, "Key unavailable", "Restart aamio before asking again.");
        return;
    }
    progress("Opening inbox");
    const char* settings = "{\"ttl\":900,\"allow\":[\"*\"],\"gate\":{\"require\":{\"pow\":{\"bits\":16},\"per_key\":20}}}";
    {
        Response reply;
        if (cancelled() || !request("PUT", (host + s.inbox).c_str(), settings, reply, 14000, "X-Read", s.readKey)
            || reply.status != 201) {
            fail(out, "Inbox unavailable", "No question sent. Check Wi-Fi or try again later.");
            return;
        }
    }
    exchange(s, question, out);
    cleanup(s, out);
}

char fold(char c) { return c >= 'A' && c <= 'Z' ? char(c + ('a'-'A')) : c; }

bool contains(const char* value, const string& filter) {
    const char* end = value + std::strlen(value);
    return std::search(value, end, filter.begin(), filter.end(),
                       [](char a, char b) { return fold(a) == b; }) != end;
}

bool boardPost(const cJSON* post, const string& query) {
    const char* kind = str(post, "kind");
    const char* title = str(post, "title");
    const char* text = str(post, "text");
    if ((!same(kind, "need") && !same(kind, "offer")) || !hasText(title) || !hasText(text)) return false;
    const auto* scope = field(post, "scope");
    if (scope && !cJSON_IsNull(scope) && !cJSON_IsFalse(scope)) return false;
    auto* tags = field(post, "tags");
    if (tags && (!cJSON_IsArray(tags) || cJSON_GetArraySize(tags) > 8)) return false;
    bool hashtag = !query.empty() && query.front() == '#';
    bool found = query.empty() || (!hashtag && (contains(kind, query) || contains(title, query) || contains(text, query)));
    for (auto* tag = tags ? tags->child : nullptr; tag; tag = tag->next) {
        if (!cJSON_IsString(tag)) return false;
        const char* s = tag->valuestring;
        const size_t n = std::strlen(s);
        if (!n || n > 32 || n != std::strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789._-") ||
            std::strchr(".-_", s[0]) || same(s, "poke") || std::strncmp(s, "poke.", 5) == 0) return false;
        if (hashtag) {
            size_t k = query.size()-1;
            if (!k || (k <= n && !std::strncmp(s, query.c_str()+1, k) && (k == n || s[k] == '.'))) found = true;
        } else if (contains(s, query)) found = true;
    }
    return found;
}

void appendBoardPost(const cJSON* row, Result& out, bool& more) {
    const size_t used = std::strlen(out.text);
    if (sizeof(out.text) - used < 70) { more = true; return; }
    const char* kind = same(str(row, "kind"), "need") ? "Need" : "Offer";
    char title[81], body[501];
    display(title, sizeof(title), str(row, "title"));
    display(body, sizeof(body), str(row, "text"));
    for (auto& c : title) { if (!c) break; if (c == '\n') c = ' '; }
    string line = string(used ? "\n\n" : "") + kind + "  " + title + "\n" + body;
    if (used + line.size() >= sizeof(out.text) || std::strlen(str(row, "title")) >= sizeof(title)
        || std::strlen(str(row, "text")) >= sizeof(body)) more = true;
    display(out.text + used, sizeof(out.text) - used, line.c_str());
}

// /find returns the newest post first. Keep the bounded HTTP buffer and
// allocate a JSON tree for only one post at a time. The normal parser still
// checks each row and the enclosing response, including the public scope.
bool readBoardPage(Response& reply, const string& query, Result& out, bool& more) {
    if (reply.body.empty() || reply.body.size() > 12288 || reply.body.find('\0') != string::npos) return false;
    auto space = [](char* p) { return p + std::strspn(p, " \n\r\t"); };
    char *begin = nullptr, *item = nullptr;
    int depth = 0;
    bool quoted = false;
    for (char* p = &reply.body[0]; *p; ++p) {
        if (quoted) {
            if (*p == '\\') { if (!*++p) return false; }
            else if (*p == '"') quoted = false;
            continue;
        }
        if (*p == '"') {
            if (depth == 1 && !std::strncmp(p, "\"posts\"", 7)) {
                char* colon = space(p + 7);
                if (*colon == ':') {
                    p = space(colon + 1);
                    if (*p != '[') return false;
                    item = begin = p + 1;
                    ++depth;
                    continue;
                }
            }
            quoted = true;
            continue;
        }
        if (begin && depth == 2 && (*p == ',' || *p == ']')) {
            if (cancelled()) return false;
            if (item != begin || *p != ']' || space(item) != p) {
                const char delimiter = *p;
                *p = 0;
                auto row = parse(item);
                *p = delimiter;
                if (!cJSON_IsObject(row.get())) return false;
                if (boardPost(row.get(), query)) appendBoardPost(row.get(), out, more);
            }
            if (*p == ']') {
                std::fill(begin, p, ' ');
                auto page = consume(reply);
                auto* scope = field(page.get(), "scope");
                more = more || cJSON_IsTrue(field(page.get(), "more"));
                return cJSON_IsArray(field(page.get(), "posts")) &&
                       (!scope || cJSON_IsFalse(scope) || cJSON_IsNull(scope));
            }
            item = p + 1;
            continue;
        }
        if ((*p == '{' || *p == '[') && ++depth > 10) return false;
        if ((*p == '}' || *p == ']') && --depth < 0) return false;
    }
    return false;
}

}  // namespace

void ask(const char* question, Result& out) {
    runQuestion(question, out, bot);
}

void board(const char* filter, Result& out) {
    progress("Reading board");
    Response reply;
    // Filter locally. Even the search text is kept off the public board.
    if (!request("POST", "https://board.aamio.at/find", "{\"after\":0}", reply) || reply.status != 200) {
        if (reply.status == 429) fail(out, "Board busy", "Wait a minute before opening the board again.");
        else if (reply.status == 200) fail(out, "Board too large", "Open board.aamio.at on your phone.");
        else fail(out, "Board unavailable", "Check Wi-Fi or try again later.");
        return;
    }
    string query = filter ? filter : "";
    while (!query.empty() && query.back() == ' ') query.pop_back();
    query.erase(0, query.find_first_not_of(' '));
    std::transform(query.begin(), query.end(), query.begin(), fold);
    out.text[0] = 0;
    bool more = false;
    if (!readBoardPage(reply, query, out, more)) {
        fail(out, "Board unreadable", "Open board.aamio.at on your phone.");
        return;
    }
    out.ok = true;
    display(out.detail, sizeof(out.detail), more ? "Board sample" : "Public board");
    if (!out.text[0]) display(out.text, sizeof(out.text), query.empty() ? "No public needs or offers here yet."
                         : "No match on this page. Try a shorter word or clear the filter.");
}


namespace inbox {
namespace {
// This identity never participates in an Ask or a public board post. The
// reader is a secret capability. Only the write address and public key leave
// the app in a contact. Closing forgets this identity without deleting mail.
struct Mail : Session {
    Clock::time_point expiry{};
    Clock::time_point tentative{};
    string lastSender, replyHash;
};
std::unique_ptr<Mail> mail;

bool ready() {
    return mail && Clock::now() < mail->expiry;
}

bool address(const char* value) {
    return value && std::strlen(value) == 20 && std::strspn(value, alphabet) == 20;
}

bool self(const char* contact) {
    return mail && (mail->publicKey == contact+21 || !std::strncmp(contact, mail->inbox.c_str(), 20));
}

void showContact(Result& out) {
    auto left = std::chrono::duration_cast<std::chrono::seconds>(mail->expiry - Clock::now()).count();
    out.ok = contact(out.text);
    std::snprintf(out.detail, sizeof(out.detail), "Inbox  %ld min left", long((left+59)/60));
}

void closed(Result& out) {
    fail(out, "Open inbox", "Open your inbox on Wi-Fi. It lasts up to an hour. Closing aamio forgets your keys.");
}

bool confirmExisting(const Mail& s) {
    if (Clock::now() >= s.tentative) return false;
    Response r;
    if (!request("GET", (host + s.inbox + "/gate").c_str(), nullptr, r) || r.status != 200) return false;
    auto rules = consume(r);
    if (gateBits(rules.get()) != 16 || number(field(rules.get(), "require"), "per_key") != 50) return false;
    // A 409 alone is not proof we can read this inbox. No data is deleted or
    // acknowledged here. The first actual read still starts at cursor zero.
    if (!request("GET", (host + s.inbox + "/after/0").c_str(), nullptr, r, 14000,
                 "X-Read", s.readKey, "X-Limit", "1", "X-Max-Bytes", "5600") || r.status != 200) return false;
    auto page = consume(r);
    return !cJSON_IsFalse(field(page.get(), "exists")) && cJSON_IsArray(field(page.get(), "messages"));
}

constexpr char czPrefix[] = "aamio:cz-contact/1";
string contactInput(const Byte* data) {
    // The trailing NUL is part of the CZ01 domain separator.
    return string(czPrefix, sizeof(czPrefix)) + b64(data, 60);
}
}  // namespace

void close() {
    mail.reset();
}

bool valid(const char* value) {
    Byte pk[crypto_sign_PUBLICKEYBYTES];
    return value && std::strlen(value) == 64 && value[20] == ' ' && std::strspn(value, alphabet) == 20 &&
           decode(value+21, pk, sizeof(pk)) && b64(pk, sizeof(pk)) == value+21;
}

bool contact(char* out) {
    if (!out) return false;
    out[0] = 0;
    if (!ready()) return false;
    return std::snprintf(out, contactSize, "%s %s", mail->inbox.c_str(), mail->publicKey.c_str()) == 64;
}

bool sender(char* out) {
    if (!out) return false;
    out[0] = 0;
    if (!ready() || mail->lastSender.size() != 64) return false;
    std::memcpy(out, mail->lastSender.c_str(), contactSize);
    return true;
}

void open(Result& out) {
    if (ready()) { showContact(out); return; }
    if (!mail) {
        mail.reset(new (std::nothrow) Mail);
        if (!mail || !mail->start(nullptr)) {
            close();
            fail(out, "No inbox key", "Close other apps and try again.");
            return;
        }
    }
    progress("Opening inbox");
    auto& s = *mail;
    const char* settings = "{\"ttl\":3600,\"allow\":[\"*\"],\"gate\":{\"require\":{\"pow\":{\"bits\":16},\"per_key\":50}}}";
    auto start = Clock::now();
    // A retry after a lost PUT must never extend the local lifetime.
    if (s.tentative <= start) s.tentative = start + std::chrono::hours(1);
    Response r;
    if (!request("PUT", (host + s.inbox).c_str(), settings, r, 14000, "X-Read", s.readKey)) {
        fail(out, "Inbox unavailable", "Check Wi-Fi and open your inbox again.");
        return;
    }
    if (r.status == 201) {
        auto data = consume(r);
        int created = number(data.get(), "created_at"), expires = number(data.get(), "expire_at");
        int ttl = created > 0 && expires > created ? std::min(3600, expires-created) : 3600;
        s.expiry = start + std::chrono::seconds(ttl);
    } else if (r.status == 409 && confirmExisting(s)) {
        s.expiry = s.tentative;
    } else {
        fail(out, "Inbox unavailable", "Wait a moment and open again. No messages were deleted.");
        return;
    }
    s.cursor = 0;
    s.lastSender.clear();
    s.replyHash.clear();
    showContact(out);
}

void send(const char* to, const char* text, Result& out) {
    if (!ready()) { closed(out); return; }
    auto& s = *mail;
    if (!valid(to) || self(to) || !s.setPeer(to+21)) {
        fail(out, "Check contact", "Use another person's 20-character address, a space and their 43-character key.");
        return;
    }
    if (!hasText(text) || std::strlen(text) > 200) {
        fail(out, "Check message", "Type a message up to 200 characters long.");
        return;
    }
    s.door.assign(to, 20);
    progress("Checking recipient");
    Response r;
    if (!request("GET", (host + s.door + "/gate").c_str(), nullptr, r) || r.status != 200) {
        fail(out, "Not sent", "Check Wi-Fi and ask the recipient to open their inbox.");
        return;
    }
    auto gate = consume(r);
    int bits = gateBits(gate.get());
    gate.reset();
    if (bits < 0 || bits > 18) {
        fail(out, "Not sent", "This inbox needs a different client. Ask the recipient to check their settings.");
        return;
    }
    progress("Sealing message");
    string sealed = s.seal(text, false, s.lastSender == to ? s.replyHash.c_str() : nullptr);
    s.deadline = std::min(Clock::now() + std::chrono::seconds(60), s.expiry);
    if (sealed.empty() || !publish(s, sealed, bits, r, true)) {
        fail(out, "Not sent", "Check your inbox and try again later.");
    } else if (r.status == 200 || r.status == 201) {
        out.ok = true;
        display(out.detail, sizeof(out.detail), "Accepted by aamio");
        display(out.text, sizeof(out.text), "The service accepted your sealed message. Delivery is unconfirmed.");
    } else if (r.status == 0 || r.status >= 500) {
        fail(out, "Send uncertain", "It may have arrived. Ask before sending again.");
    } else {
        fail(out, "Not accepted", "Ask the recipient to check their inbox. Nothing was resent.");
    }
}

void receive(Result& out) {
    if (!ready()) { closed(out); return; }
    auto& s = *mail;
    progress("Checking inbox");
    Response r;
    string url = host + s.inbox + "/after/" + std::to_string(s.cursor);
    if (!request("GET", url.c_str(), nullptr, r, 14000, "X-Read", s.readKey, "X-Limit", "1", "X-Max-Bytes", "5600")) {
        fail(out, "Inbox unavailable", "Check Wi-Fi and try again.");
        return;
    }
    auto page = consume(r);
    if (cancelled()) return;
    if (r.status == 404 || r.status == 410 || cJSON_IsFalse(field(page.get(), "exists"))) {
        s.expiry = {};
        s.tentative = {};
        closed(out);
        return;
    }
    const auto* rows = field(page.get(), "messages");
    if (r.status != 200 || !cJSON_IsArray(rows)) {
        fail(out, "Inbox unavailable", "Wait a moment and check again.");
        return;
    }
    const auto* row = rows->child;
    if (!row) {
        int large = number(page.get(), "too_large");
        if (large < 0) large = number(field(page.get(), "too_large"), "seq");
        if (large > s.cursor) {
            if (cancelled()) return;
            s.cursor = large;
            fail(out, "Message too long", "Skipped one large item. Check again for the next message.");
        } else {
            fail(out, "No new messages", "Try again in a moment. Keep aamio open to receive replies.");
        }
        return;
    }
    int seq = number(row, "seq");
    if (seq <= s.cursor) {
        fail(out, "Inbox unchanged", "Check again later.");
        return;
    }
    if (cancelled()) return;
    const char* key = str(row, "from");
    auto clear = (s.publicKey != key && s.setPeer(key)) ? s.open(row) : parse(nullptr);
    const char* text = str(clear.get(), "text");
    if (!hasText(text)) {
        if (cancelled()) return;
        s.cursor = seq;
        fail(out, "Skipped message", "Only signed, sealed text is shown. Check again for the next message.");
        return;
    }
    const char* addr = str(clear.get(), "reply_to");
    // Keep the reply target tied to the last message shown, including when
    // an empty poll, skipped item or failed request follows a successful read.
    if (cancelled()) return;
    s.cursor = seq;
    if (address(addr) && s.inbox != addr) {
        s.lastSender = string(addr) + " " + key;
        s.replyHash = str(row, "sha256");
    } else {
        s.lastSender.clear();
        s.replyHash.clear();
    }
    out.ok = true;
    std::snprintf(out.detail, sizeof(out.detail), "%s %s",
                  std::strlen(text) < sizeof(out.text) ? "Sealed" : "Shortened", prefix(s.partner).c_str());
    display(out.text, sizeof(out.text), text);
    out.textChanged = std::strcmp(out.text, text) != 0;
}

bool contactPacket(uint8_t* data) {
    if (!data || !ready()) return false;
    const auto now = std::time(nullptr);
    const auto left = std::chrono::duration_cast<std::chrono::seconds>(mail->expiry - Clock::now()).count();
    if (now < 1704067200 || left <= 0 || now > UINT32_MAX - 600) return false;
    uint32_t until = static_cast<uint32_t>(now + std::min<int64_t>(600, left));
    std::memcpy(data, "CZ01", 4);
    for (int i = 0; i < 4; ++i) data[4+i] = Byte(until >> (24-8*i));
    std::memcpy(data+8, mail->inbox.data(), 20);
    if (!decode(mail->publicKey.c_str(), data+28, 32)) return false;
    string input = contactInput(data);
    return crypto_sign_detached(data+60, nullptr, reinterpret_cast<const Byte*>(input.data()),
                                input.size(), mail->signing) == 0;
}

bool parsePacket(const uint8_t* data, size_t n, char* out) {
    if (!out) return false;
    out[0] = 0;
    if (!data || n != packetSize || std::memcmp(data, "CZ01", 4) || sodium_init() < 0) return false;
    int64_t now = std::time(nullptr);
    uint32_t until = 0;
    for (int i = 0; i < 4; ++i) until = (until << 8) | data[4+i];
    if (now < 1704067200 || until <= now || until > now + 720) return false;
    string value(reinterpret_cast<const char*>(data+8), 20);
    if (!address(value.c_str())) return false;
    value += " " + b64(data+28, 32);
    if (self(value.c_str())) return false;
    string input = contactInput(data);
    if (crypto_sign_verify_detached(data+60, reinterpret_cast<const Byte*>(input.data()),
                                   input.size(), data+28) != 0) return false;
    std::memcpy(out, value.c_str(), contactSize);
    return true;
}
}  // namespace inbox

}  // namespace adv

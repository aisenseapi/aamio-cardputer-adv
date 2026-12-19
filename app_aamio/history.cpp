/*
 * SPDX-FileCopyrightText: 2026 AI SENSE AS
 * SPDX-License-Identifier: MIT
 */
#include "history.h"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sodium.h>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#endif

namespace adv::history {
namespace {
#if defined(ADV_HISTORY_TEST) && !defined(ESP_PLATFORM)
constexpr char root[] = "card";
constexpr char file[] = "card/AAMIOADV.HST";
#else
constexpr char root[] = "/sdcard/";
constexpr char file[] = "/sdcard/AAMIOADV.HST";
#endif
constexpr unsigned limit = 8, maxText = 1536, page = 512;
constexpr off_t fileSize = 2 * page + (limit + 1) * maxText;
#ifdef _WIN32
constexpr int binary = O_BINARY;
bool flush(int fd) { return _commit(fd) == 0; }
#else
constexpr int binary = 0;
bool flush(int fd) { return fsync(fd) == 0; }
#endif

// Two alternating indexes and a spare payload slot let us flush a new message
// before retiring the oldest. Checksums detect corruption, not authorship.
struct Row {
    uint32_t bytes;
    unsigned char digest[32];
};
struct Index {
    char magic[24] = "aamio:ADV:history:v1";
    uint32_t serial = 0;
    Row rows[limit] = {};
    unsigned char digest[32] = {};
    unsigned used() const { return serial < limit ? serial : limit; }
    off_t offset(unsigned i) const { return 2 * page + (serial - 1 - i) % (limit + 1) * maxText; }
};
static_assert(sizeof(Index) == 348 && sizeof(Index) <= page, "Fixed on-card format");

void hash(const void* p, size_t n, unsigned char* out) {
    crypto_hash_sha256(out, static_cast<const unsigned char*>(p), n);
}
bool valid(const Index& idx, unsigned copy) {
    unsigned char actual[32];
    if (std::memcmp(idx.magic, "aamio:ADV:history:v1", 21) || idx.serial % 2 != copy) return false;
    hash(&idx, offsetof(Index, digest), actual);
    if (sodium_memcmp(actual, idx.digest, sizeof actual)) return false;
    for (unsigned i = 0; i < idx.used(); ++i)
        if (!idx.rows[i].bytes || idx.rows[i].bytes > maxText) return false;
    return true;
}
std::atomic_flag busy = ATOMIC_FLAG_INIT;
struct File {
    bool acquired = !busy.test_and_set(std::memory_order_acquire);
    int fd = -1;
    ~File() {
        if (fd >= 0) close(fd);
        if (acquired) busy.clear(std::memory_order_release);
    }
    bool at(off_t offset) const { return lseek(fd, offset, SEEK_SET) == offset; }
    bool put(const void* p, size_t n) const { return write(fd, p, n) == static_cast<ssize_t>(n); }
    bool get(void* p, size_t n) const { return read(fd, p, n) == static_cast<ssize_t>(n); }
    bool checkPayload(off_t offset, const char* text, size_t n) const {
        if (!at(offset)) return false;
        char buf[128];
        for (size_t pos = 0; pos < n; pos += sizeof buf) {
            const size_t part = n - pos < sizeof buf ? n - pos : sizeof buf;
            if (!get(buf, part)) return false;
            // A valid index with a damaged payload can be repaired in place
            // from the matching message, preserving the remaining rows.
            if (std::memcmp(buf, text + pos, part))
                return at(offset) && put(text, n) && clear(maxText - n) && flush(fd);
        }
        return true;
    }
    bool clear(size_t n) const {
        static constexpr unsigned char zeros[page] = {};
        while (n) {
            const size_t part = n < page ? n : page;
            if (!put(zeros, part)) return false;
            n -= part;
        }
        return true;
    }
    bool commit(Index& idx) const {
        hash(&idx, offsetof(Index, digest), idx.digest);
        return at(idx.serial % 2 * page) && put(&idx, sizeof idx) && flush(fd);
    }
    bool start(Index& idx, bool writing) {
        if (!acquired || !mounted()) return false;
        fd = open(file, binary | (writing ? O_RDWR : O_RDONLY));
        if (fd < 0) {
            if (!writing || errno != ENOENT) return false;
            fd = open(file, binary | O_RDWR | O_CREAT | O_EXCL, 0600);
            return fd >= 0 && clear(fileSize) && commit(idx);
        }
        // Never truncate or reuse a foreign file, even on a name collision.
        if (lseek(fd, 0, SEEK_END) != fileSize) return false;
        Index other;
        if (!at(0) || !get(&idx, sizeof idx) || !at(page) || !get(&other, sizeof other)) return false;
        const bool first = valid(idx, 0), second = valid(other, 1);
        if (second && (!first || other.serial > idx.serial)) idx = other;
        return first || second;
    }
};
}  // namespace

bool mounted() {
    DIR* dir = opendir(root);
    return dir && closedir(dir) == 0;
}

unsigned count() {
    File f;
    Index idx;
    return f.start(idx, false) ? idx.used() : 0;
}

bool save(const char* message) {
    const size_t n = message ? strnlen(message, maxText + 1) : 0;
    if (!n || n > maxText) return false;
    File f;
    Index idx;
    if (!f.start(idx, true)) return false;
    Row next{};
    next.bytes = n;
    hash(message, n, next.digest);
    // The card may have been removed after the index commit but before the
    // retired slot was cleared. Retrying must not evict another entry.
    const auto& latest = idx.rows[0];
    const bool same = idx.used() && latest.bytes == n &&
        !sodium_memcmp(latest.digest, next.digest, sizeof next.digest);
    if (same) {
        if (!f.checkPayload(idx.offset(0), message, n)) return false;
    } else {
        if (idx.serial == UINT32_MAX) return false;
        ++idx.serial;
        std::memmove(idx.rows + 1, idx.rows, (limit - 1) * sizeof(Row));
        idx.rows[0] = next;
        if (!f.at(idx.offset(0)) || !f.put(message, n) || !f.clear(maxText - n) ||
            !flush(f.fd) || !f.commit(idx)) return false;
    }
    return idx.serial <= limit || (f.at(idx.offset(limit)) && f.clear(maxText) && flush(f.fd));
}

bool load(unsigned index, char* dst, size_t size) {
    if (!dst || !size) return false;
    dst[0] = 0;
    File f;
    Index idx;
    if (!f.start(idx, false) || index >= idx.used() || idx.rows[index].bytes >= size) return false;
    const auto& row = idx.rows[index];
    if (f.at(idx.offset(index)) && f.get(dst, row.bytes) && !std::memchr(dst, 0, row.bytes)) {
        unsigned char actual[32];
        hash(dst, row.bytes, actual);
        if (!sodium_memcmp(actual, row.digest, sizeof actual)) {
            dst[row.bytes] = 0;
            return true;
        }
    }
    sodium_memzero(dst, row.bytes);
    return false;
}
}  // namespace adv::history

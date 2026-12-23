// SPDX-License-Identifier: MIT
#include "bt_cast.h"
#include <cstring>
#include <sodium.h>

#ifndef ADV_HOST_UI
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_bt.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <nimble/nimble_port.h>
#include <host/ble_hs.h>
#include <host/ble_gap.h>
#include <host/ble_hs_id.h>
#endif

namespace adv::bt {
namespace {
constexpr uint32_t duration = 60000, pendingLife = 20000, visibleLife = 15000;
constexpr unsigned limit = 8;
// AD type 0x21 and 08ab2727-f145-407d-a6dd-8124eedfe279 in Bluetooth byte order.
constexpr uint8_t service[] = {
    0x21, 0x79, 0xe2, 0xdf, 0xee, 0x24, 0x81, 0xdd, 0xa6,
    0x7d, 0x40, 0x45, 0xf1, 0x27, 0x27, 0xab, 0x08
};
constexpr unsigned partBytes = payloadSize - 1, checksumBytes = 4;
constexpr size_t fieldLength = sizeof service + payloadSize;
static_assert(partCount * partBytes == 32 + checksumBytes && fieldLength + 1 == advertisementSize);
// Two independent senders may have the same six-bit tag.
struct Choices {
    uint8_t value[2][partBytes], count;
    bool insert(const uint8_t* data) {
        for (unsigned i=0; i<count; ++i)
            if (!std::memcmp(value[i], data, partBytes)) return false;
        if (count) std::memcpy(value[1], value[0], partBytes);
        std::memcpy(value[0], data, partBytes);
        if (count < 2) ++count;
        return true;
    }
    void remove(unsigned i) {
        --count;
        if (i != count) std::memcpy(value[i], value[count], partBytes);
        std::memset(value[count], 0, partBytes);
    }
};
struct Pending {
    Choices parts[partCount];
    uint8_t tag;
    bool used;
    uint32_t first;
};
struct Contact {
    uint8_t key[32];
    int rssi;
    uint32_t seen;
};
Pending pending[12]{};
Contact contacts[limit]{};
uint8_t own[32]{};
unsigned used = 0;
Mode active = Mode::Off;
uint32_t started = 0;
const char* problem = "";

bool fail(const char* reason) {
    problem = reason;
    return false;
}
bool validPart(const uint8_t* p) {
    return p && p[0] < 192 && (p[0] < 128 || (p[0] & 63) == (p[9] & 63));
}
void expire(uint32_t now) {
    for (auto& p : pending)
        if (p.used && now - p.first >= pendingLife) p = {};
    unsigned kept = 0;
    for (unsigned i = 0; i < used; ++i)
        if (now - contacts[i].seen < visibleLife) contacts[kept++] = contacts[i];
    while (used > kept) contacts[--used] = {};
}
Pending& slot(uint8_t tag, uint32_t now) {
    Pending* next = pending;
    for (auto& p : pending) {
        if (p.used && p.tag == tag) return p;
        if (!p.used || (next->used && now - p.first > now - next->first)) next = &p;
    }
    *next = {};
    next->first = now;
    next->used = true;
    next->tag = tag;
    return *next;
}
bool remember(const uint8_t* key, int rssi, uint32_t now) {
    unsigned i = 0;
    while (i < used && std::memcmp(contacts[i].key, key, 32)) ++i;
    if (i < used) {
        for (; i + 1 < used; ++i) contacts[i] = contacts[i + 1];
        --used;
    } else {
        if (used == limit && rssi <= contacts[limit - 1].rssi) return false;
        if (crypto_core_ed25519_is_valid_point(key) != 1) return false;
        if (used == limit) --used;
    }
    i = used++;
    while (i && contacts[i - 1].rssi < rssi) {
        contacts[i] = contacts[i - 1];
        --i;
    }
    auto& c = contacts[i];
    std::memcpy(c.key, key, 32);
    c.rssi = rssi;
    c.seen = now;
    return true;
}
} // namespace

bool fragment(const uint8_t* key, unsigned part, uint8_t* out) {
    if (!key || !out || part >= partCount) return false;
    uint8_t digest[crypto_hash_sha256_BYTES];
    if (crypto_hash_sha256(digest, key, 32) != 0) return false;
    uint8_t data[32 + checksumBytes];
    std::memcpy(data, key, 32);
    std::memcpy(data + 32, digest, checksumBytes);
    out[0] = (part << 6) | (digest[0] & 63);
    std::memcpy(out + 1, data + part * partBytes, partBytes);
    return true;
}

bool advertisement(const uint8_t* key, unsigned part, uint8_t* out) {
    // Nonconnectable, nonscannable. Only the Service Data field is present.
    if (!out || !fragment(key, part, out + 1 + sizeof service)) return false;
    out[0] = fieldLength;
    std::memcpy(out + 1, service, sizeof service);
    return true;
}

const uint8_t* payloadFromAdvertisement(const uint8_t* data, size_t length) {
    if (!data || length != advertisementSize || data[0] != fieldLength ||
        std::memcmp(data + 1, service, sizeof service)) return nullptr;
    const auto* p = data + 1 + sizeof service;
    return validPart(p) ? p : nullptr;
}

bool receive(const uint8_t* p, size_t length, int rssi, uint32_t now) {
    if (active != Mode::Find || now - started >= duration || length != payloadSize ||
        !validPart(p) || rssi < -127 || rssi > 20) return false;
    expire(now);
    auto& f = slot(p[0] & 63, now);
    if (!f.parts[p[0] >> 6].insert(p + 1)) return false;
    // At most eight combinations. A valid match consumes only its own parts.
    auto& a = f.parts[0];
    auto& b = f.parts[1];
    auto& c = f.parts[2];
    for (unsigned i=0; i<a.count; ++i)
    for (unsigned j=0; j<b.count; ++j)
    for (unsigned k=0; k<c.count; ++k) {
        uint8_t data[32 + checksumBytes], digest[crypto_hash_sha256_BYTES];
        std::memcpy(data, a.value[i], partBytes);
        std::memcpy(data + partBytes, b.value[j], partBytes);
        std::memcpy(data + 2*partBytes, c.value[k], partBytes);
        if (crypto_hash_sha256(digest, data, 32) ||
            std::memcmp(data + 32, digest, checksumBytes) || !std::memcmp(data, own, 32) ||
            !remember(data, rssi, now)) continue;
        a.remove(i);
        b.remove(j);
        c.remove(k);
        if (!a.count && !b.count && !c.count) f = {};
        return true;
    }
    return false;
}

Mode mode() { return active; }
const char* error() { return problem; }
unsigned count() { return used; }
bool result(unsigned index, char* key, int& rssi) {
    if (!key || index >= used) return false;
    const auto& c = contacts[index];
    sodium_bin2base64(key, 44, c.key, 32, sodium_base64_VARIANT_URLSAFE_NO_PADDING);
    rssi = c.rssi;
    return true;
}
unsigned secondsLeft(uint32_t now) {
    uint32_t age = now - started;
    if (active == Mode::Off || age >= duration) return 0;
    return (duration - age + 999) / 1000;
}

#ifdef ADV_HOST_UI
uint32_t freeHeap() { return 0; }
uint32_t largestBlock() { return 0; }
namespace {
bool openRadio() { return true; }
void closeRadio() {}
bool pollRadio(uint32_t) { return true; }
} // namespace
#else
uint32_t freeHeap() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
uint32_t largestBlock() { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }

namespace {
// Only the NimBLE host writes the ring. A busy UI may drop a repeated packet.
// Hashing, point checks and the results list stay on the app task.
struct Report {
    uint8_t bytes[payloadSize];
    int8_t rssi;
    uint32_t at;
};
constexpr unsigned capacity = 16;
Report ring[capacity]{};
std::atomic<unsigned> head{0}, tail{0};
std::atomic<bool> ready{false}, reset{false}, exited{false};
bool ownsRadio = false, hasTask = false, restartRequired = false;
unsigned nextPart = 0;
ble_hs_sync_fn* oldSync = nullptr;
ble_hs_reset_fn* oldReset = nullptr;

uint32_t radioMillis() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }
void reportHeap(const char* phase) {
    ESP_LOGI("BT Cast", "%s internal free %u, largest %u", phase,
             static_cast<unsigned>(freeHeap()), static_cast<unsigned>(largestBlock()));
}
int discovery(struct ble_gap_event* event, void*) {
    if (event->type != BLE_GAP_EVENT_DISC) return 0;
    const auto& desc = event->disc;
    const auto* payload = payloadFromAdvertisement(desc.data, desc.length_data);
    if (!payload) return 0;
    unsigned i = head.load();
    unsigned next = (i + 1) % capacity;
    if (next == tail.load()) return 0;
    auto& report = ring[i];
    std::memcpy(report.bytes, payload, sizeof report.bytes);
    report.rssi = desc.rssi;
    report.at = radioMillis();
    head.store(next);
    return 0;
}
void runHost(void*) {
    nimble_port_run();
    exited.store(true);
    vTaskDelete(nullptr);
}
void closeRadio() {
    if (!ownsRadio || restartRequired) return;
    if (hasTask) {
        if (ble_gap_adv_active()) ble_gap_adv_stop();
        if (ble_gap_disc_active()) ble_gap_disc_cancel();
        // Stop and join the event loop before freeing its queue or reusing the ring.
        const int rc = nimble_port_stop();
        const uint32_t end = radioMillis();
        while (!rc && !exited.load() && radioMillis() - end < 500) vTaskDelay(1);
        if (rc || !exited.load()) {
            // A live host may still reference its queue. Never free or reuse it.
            restartRequired = true;
            fail("BT stop failed. Restart ADV.");
            return;
        }
        hasTask = false;
    }
    ble_hs_cfg.sync_cb = oldSync;
    ble_hs_cfg.reset_cb = oldReset;
    head.store(0);
    tail.store(0);
    sodium_memzero(ring, sizeof ring);
    if (nimble_port_deinit() != ESP_OK) {
        restartRequired = true;
        fail("BT still busy. Restart ADV.");
    }
    ownsRadio = false;
    reportHeap("Closed");
}
bool advertise(uint32_t left) {
    constexpr uint32_t partDuration = 1000;
    uint8_t data[advertisementSize];
    struct ble_gap_adv_params params{};
    params.conn_mode = BLE_GAP_CONN_MODE_NON;
    // With GEN the controller would still accept scan requests (ADV_SCAN_IND).
    params.disc_mode = BLE_GAP_DISC_MODE_NON;
    params.itvl_min = 160; // 100 to 120 ms
    params.itvl_max = 192;
    // Each part expires independently, even if display updates stall.
    if (!advertisement(own, nextPart, data) ||
        ble_gap_adv_set_data(data, sizeof data) != 0 ||
        ble_gap_adv_start(BLE_OWN_ADDR_RANDOM, nullptr, left < partDuration ? left : partDuration,
                          &params, nullptr, nullptr) != 0)
        return fail("Can't share. Try again.");
    nextPart = (nextPart + 1) % partCount;
    return true;
}
bool openRadio() {
    const uint32_t begin = radioMillis();
    // The factory Keyboard owns its BLE stack until reboot. Never stop it,
    // replace its callbacks, change saved bonds or borrow its advertising slot.
    if (restartRequired || ownsRadio || esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_IDLE)
        return fail("BT busy. Restart ADV.");
    reportHeap("Before");
    if (freeHeap() < 80 * 1024 || largestBlock() < 16 * 1024)
        return fail("Low memory. Restart ADV.");
    if (nimble_port_init() != ESP_OK) return fail("BT unavailable. Restart ADV.");
    ownsRadio = true;
    oldSync = ble_hs_cfg.sync_cb;
    oldReset = ble_hs_cfg.reset_cb;
    ready.store(false);
    reset.store(false);
    exited.store(false);
    ble_hs_cfg.sync_cb = []() { ready.store(true); };
    ble_hs_cfg.reset_cb = [](int) { reset.store(true); };
    // The IDF 5.4.2 wrapper always returns ESP_OK, even if task creation fails.
    if (xTaskCreatePinnedToCore(runHost, "cast_host", NIMBLE_HS_STACK_SIZE, nullptr,
                                configMAX_PRIORITIES - 4, nullptr, NIMBLE_CORE) != pdPASS)
        return fail("Low memory. Restart ADV.");
    hasTask = true;
    while (!ready.load() && !reset.load() && radioMillis() - begin < 2500) vTaskDelay(1);
    uint32_t elapsed = radioMillis() - begin;
    if (!ready.load() || reset.load() || elapsed >= duration)
        return fail("BT not ready. Try again.");
    reportHeap("Ready");
    if (active == Mode::Share) {
        ble_addr_t addr{};
        if (ble_hs_id_gen_rnd(1, &addr) != 0 || ble_hs_id_set_rnd(addr.val) != 0)
            return fail("Can't share. Try again.");
        nextPart = 0;
        return advertise(duration - elapsed);
    }
    struct ble_gap_disc_params params{};
    params.passive = 1;
    params.filter_duplicates = 0; // Consecutive reports can carry different parts.
    params.itvl = 160;
    params.window = 80;
    if (ble_gap_disc(BLE_OWN_ADDR_PUBLIC, duration - elapsed, &params, discovery, nullptr) != 0)
        return fail("Can't scan. Try again.");
    return true;
}
bool pollRadio(uint32_t now) {
    if (reset.load()) return fail("BT stopped. Try again.");
    const uint32_t left = duration - (now - started);
    if (active == Mode::Share) return ble_gap_adv_active() || advertise(left);
    // Drain only the reports queued at entry, so scanning cannot starve input.
    unsigned end = head.load();
    while (tail.load() != end) {
        unsigned i = tail.load();
        Report report = ring[i];
        tail.store((i + 1) % capacity);
        if (radioMillis() - report.at < pendingLife)
            receive(report.bytes, sizeof report.bytes, report.rssi, now);
    }
    if (left > 250 && !ble_gap_disc_active()) return fail("Scan stopped. Try again.");
    return true;
}
} // namespace
#endif

namespace {
void finish() {
    active = Mode::Off;
    closeRadio();
    sodium_memzero(own, sizeof own);
    sodium_memzero(pending, sizeof pending);
}
} // namespace

void stop() {
    finish();
    sodium_memzero(contacts, sizeof contacts);
    used = 0;
}
bool start(Mode requested, const uint8_t* key, uint32_t now) {
    if (active != Mode::Off) return fail("Stop BT Cast first.");
    problem = "";
    stop();
    if (requested != Mode::Share && requested != Mode::Find) return fail("Choose Share or Find.");
    if (!key || sodium_init() < 0 || crypto_core_ed25519_is_valid_point(key) != 1)
        return fail("Open My contact first.");
    std::memcpy(own, key, sizeof own);
    active = requested;
    started = now;
    if (openRadio()) return true;
    finish();
    return false;
}
void tick(uint32_t now) {
    if (active == Mode::Off) return;
    if (now - started >= duration) {
        expire(started + duration);
        finish();
        return;
    }
    expire(now);
    if (!pollRadio(now)) finish();
}
} // namespace adv::bt

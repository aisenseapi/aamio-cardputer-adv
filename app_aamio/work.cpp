#include "work.h"
#include "device_store.h"
#include "cast.h"
#include "proof.h"
#include "inbox.h"
#include "live_request.h"
#include "sound.h"
#include "engine/aamio_engine.h"
#include <hal.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <ctime>
#include <atomic>
#include <cstring>
#include <cstdio>
#include <sodium.h>

namespace adv {
namespace {
enum State { Idle, Running, Ready };
std::atomic<State> state{Idle};
std::atomic<bool> abortJob{false};
portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
char stage[60] = {};
struct Work {
    Job job;
    char input[1537];
    char password[65];
    unsigned mode;
    Result result;
    Access access;
};
Work* work = nullptr;

void note(Result& r, const char* title, const char* text, bool ok = false) {
    r.ok = ok;
    snprintf(r.detail, sizeof(r.detail), "%s", title);
    snprintf(r.text, sizeof(r.text), "%s", text);
}

bool clockReady() {
    if (time(nullptr) >= 1704067200) return true;
    progress("Setting clock...");
    for (int i = 0; i < 60 && waitMs(200); ++i)
        if (time(nullptr) >= 1704067200) return true;
    return false;
}

void run(Work& w) {
    Result& r = w.result;
    if (w.job==Job::Create || w.job==Job::Unlock || w.job==Job::ChangeLock || w.job==Job::ReplaceIdentity ||
        w.job==Job::NoLock || w.job==Job::EnableLock || w.job==Job::DisableLock) {
        progress("Checking local lock");
        if (!cancelled()) {
            if (w.job==Job::ChangeLock)
                r.ok=(device::unlocked() || device::unlock(w.input,false)) &&
                     !cancelled() && device::change(w.input,w.password);
            else if (w.job==Job::NoLock) r.ok=device::openOff(true);
            else if (w.job==Job::EnableLock) r.ok=device::enable(w.password);
            else if (w.job==Job::DisableLock)
                r.ok=(device::unlocked() || device::unlock(w.password,false)) &&
                     !cancelled() && device::disable(w.password);
            else if (w.job==Job::ReplaceIdentity) r.ok=device::replace(w.password,w.mode==1);
            else r.ok=device::unlock(w.password,w.job==Job::Create);
        }
        sodium_memzero(w.input,sizeof w.input);
        return;
    }
    if (w.job == Job::CastText || w.job == Job::CastContact) {
        uint8_t card[inbox::packetSize]{};
        const uint8_t* data = reinterpret_cast<const uint8_t*>(w.input);
        size_t length = std::strlen(w.input);
        if (w.job == Job::CastContact) {
            if (!inbox::contactPacket(card)) {
                note(r, "No current contact", "Open Messages with M. Check the clock and open your inbox first.");
                return;
            }
            const auto now = std::time(nullptr);
            const uint32_t expiry = (uint32_t(card[4]) << 24) | (uint32_t(card[5]) << 16) |
                                    (uint32_t(card[6]) << 8) | card[7];
            if (now < 1704067200 || expiry <= now + 8) {
                note(r, "Contact expiring", "Open a fresh inbox in Messages before sharing this contact.");
                return;
            }
            data = card;
            length = sizeof(card);
        } else {
            bool valid = length && length <= 128;
            for (size_t i = 0; valid && i < length; ++i) valid = data[i] >= 32 && data[i] <= 126;
            if (!valid) {
                note(r, "Check text", "Use 1 to 128 printable ASCII characters.");
                return;
            }
        }
        progress("Point IR at the receiver");
        if (ircast::send(data, length, cancelled))
            note(r, "IR Cast sent", "No receipt. Check the receiving screen.", true);
        else if (cancelled())
            note(r, "IR Cast stopped", "The receiver may have seen part of the signal.");
        else
            note(r, "IR Cast failed", "Check the sender. Review before trying again.");
        return;
    }
    if (w.job == Job::Local || w.job == Job::Silent) {
        const char* why = nullptr;
        const bool ok = w.job == Job::Local ? aamio::roundTrip(w.input, &why) : aamio::earshotTest(&why);
        note(r, ok ? (w.job == Job::Local ? "Receipt OK" : "Decoded correctly") : "Try again", why ? why : "", ok);
        return;
    }
    if (w.job == Job::Listen || w.job == Job::Play) {
        sound(w.job == Job::Listen, w.input, w.mode, r);
        return;
    }
    if (w.job == Job::PlayContact || w.job == Job::HearContact) {
        soundContact(w.job == Job::HearContact, w.mode, r);
        return;
    }
    auto& hal = GetHAL();
    if (w.job == Job::Scan || w.job == Job::Connect || w.job == Job::JoinSaved) {
        progress("Starting Wi-Fi...");
        hal.espNowDeinit();
        hal.wifiInit();
        if (cancelled()) return;
        if (w.job == Job::Scan) {
            progress("Finding networks...");
            std::vector<Hal::ScanResult_t> found;
            hal.wifiScan(found);
            for (const auto& entry : found) {
                if (w.access.count >= 6 || entry.second.empty() || entry.second.size() > 32) continue;
                bool exists = false;
                for (unsigned i = 0; i < w.access.count; ++i)
                    if (entry.second == w.access.names[i]) exists = true;
                if (!exists) snprintf(w.access.names[w.access.count++], 33, "%s", entry.second.c_str());
            }
            r.ok = true;
            return;
        }
        const bool saved = w.job == Job::JoinSaved;
        progress(saved ? "Joining saved Wi-Fi" : "Joining network...");
        // This connection must not replace the factory app's saved password.
        if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK) {
            note(r,"Wi-Fi unavailable","Close the app and try Wi-Fi again.");
            return;
        }
        // Repeat only the local association, never an application request.
        auto join = [&]() {
            return !cancelled() && hal.wifiConnect(w.input, w.password) && online();
        };
        bool joined = join();
        if (!joined && saved && !cancelled()) {
            // End any association still waiting for an IP before a second attempt.
            esp_wifi_disconnect();
            progress("Retrying saved Wi-Fi");
            if (waitMs(1200)) joined = join();
        }
        esp_wifi_set_storage(WIFI_STORAGE_FLASH);
        sodium_memzero(w.password, sizeof(w.password));
        if (cancelled()) {
            if (joined) hal.wifiDisconnect();
            return;
        }
        if (!joined) {
            note(r,"No connection","Check the password and signal. Use a 2.4 GHz network.");
            return;
        }
        if (!clockReady()) {
            if (cancelled()) { hal.wifiDisconnect(); return; }
            note(r,"Clock not set","Wi-Fi joined. Wait a few seconds and retry. Check internet access.");
            return;
        }
        note(r,"Wi-Fi ready","Connected. Review your draft before sending.",true);
        return;
    }
    if (w.job==Job::Read && !w.mode && !cancelled() && inbox::readAlert(r)) return;
    adv::LiveRequestScope alerts(w.job==Job::Poll && w.mode==1);
    if (!online()) {
        note(r,"Wi-Fi needed","Choose Wi-Fi to connect. Your draft is still here.");
        return;
    }
    if (!clockReady()) {
        note(r,"Check the clock","Connect to the internet so the clock can be set.");
        return;
    }
    if (cancelled()) return;
    switch (w.job) {
        case Job::Ask: ask(w.input, r); break;
        case Job::Board: board(w.input, r); break;
        case Job::Check: checkProof(w.input, r); break;
        case Job::Saved: checkSavedProof(r); break;
        case Job::Anchor: anchorProof(w.input, r); break;
        case Job::Poll: w.mode==1 ? inbox::live(r) : inbox::poll(r); break;
        case Job::Hello: inbox::answer(w.input,r); break;
        case Job::Pair: inbox::pairStep(w.input,w.password,r); break;
        case Job::Open: inbox::open(r); break;
        case Job::Read: w.mode==1 ? inbox::receivePair(r) : inbox::receive(r); break;
        case Job::Send: inbox::send(w.password,w.input,r,w.mode); break;
        default: note(r,"No action","Return to the menu."); break;
    }
}

void execute(void*) {
    run(*work);
    sodium_memzero(work->password, sizeof(work->password));
    state.store(Ready, std::memory_order_release);
    vTaskDelete(nullptr);
}
}  // namespace

bool online() {
    if (!GetHAL().isWifiConnected()) return false;
    wifi_ap_record_t ap{};
    esp_netif_ip_info_t ip{};
    auto* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    return sta && esp_wifi_sta_get_ap_info(&ap) == ESP_OK &&
        esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr != 0;
}

bool cancelled() { return abortJob.load(); }
bool busy() { return state.load() != Idle; }

bool waitMs(unsigned ms) {
    while (ms && !cancelled()) {
        unsigned part = ms > 80 ? 80 : ms;
        vTaskDelay(pdMS_TO_TICKS(part) ? pdMS_TO_TICKS(part) : 1);
        ms -= part;
    }
    return !cancelled();
}

void cancel() {
    abortJob.store(true);
    progress("Stopping...");
}
void progress(const char* value) {
    portENTER_CRITICAL(&guard);
    if (!cancelled() || !strcmp(value, "Stopping...")) strlcpy(stage, value, sizeof(stage));
    portEXIT_CRITICAL(&guard);
}
void status(char* dst, size_t size) {
    portENTER_CRITICAL(&guard);
    strlcpy(dst, stage, size);
    portEXIT_CRITICAL(&guard);
}
bool begin(Job job, const char* input, const char* secret, unsigned mode) {
    if (busy() || !input || !secret || strlen(input) >= sizeof(Work::input) || strlen(secret) > 64) return false;
    work = new (std::nothrow) Work{};
    if (!work) return false;
    work->job = job;
    work->mode = mode;
    strlcpy(work->input,input,sizeof(work->input));
    strlcpy(work->password,secret,sizeof(work->password));
    abortJob.store(false);
    progress("Starting...");
    state.store(Running);
    const unsigned stack = (job == Job::Local || job == Job::Silent) ? 4096 : 14336;
    if (xTaskCreate(execute, "aamio_action", stack, nullptr, tskIDLE_PRIORITY + 1, nullptr) == pdPASS) return true;
    sodium_memzero(work,sizeof(*work));
    delete work;
    work = nullptr;
    state.store(Idle);
    return false;
}
bool complete(Result& output, Access& access) {
    if (state.load(std::memory_order_acquire) != Ready) return false;
    output = work->result;
    access = work->access;
    sodium_memzero(work,sizeof(*work));
    delete work;
    work = nullptr;
    state.store(Idle);
    return true;
}
}  // namespace adv

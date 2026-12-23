// SPDX-License-Identifier: MIT
#include "radio.h"

#include <cstring>
#include <new>
#include <esp_random.h>
#include <esp_wifi.h>
#include <espnow.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <hal.h>

namespace adv::radio {
namespace {

// The V0.3 Chat app uses Espressif esp-now 2.5.2 DATA frames. Keep that
// wire layout but use the IDF API directly, without the factory text logger,
// automatic forwarding, indefinite send wait or shared std::string.
constexpr uint8_t broadcast[6] = {255, 255, 255, 255, 255, 255};
constexpr uint8_t dataTag = (2u << 4) | ESPNOW_DATA_TYPE_DATA;
struct __attribute__((packed)) Header {
    uint8_t tag, length;
    espnow_frame_head_t flags;
    uint8_t destination[6], source[6];
};
static_assert(sizeof(Header) == 20 && sizeof(Header) + maxText <= ESP_NOW_MAX_DATA_LEN);
static_assert(maxText <= ESPNOW_DATA_LEN);

struct Recent {
    uint8_t source[6];
    uint16_t magic;
    TickType_t time;
};

struct Inbox {
    static constexpr unsigned depth = 4;
    char lines[depth][maxText + 1];
    unsigned first, count, cursor;
    Recent seen[8];
};

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
Inbox* inbox = nullptr;
bool initialized = false;
bool changedPower = false;
wifi_ps_type_t savedPower;
uint8_t savedPrimary = 0;
wifi_second_chan_t savedSecondary;
uint8_t local[6];

bool printable(const uint8_t* data, size_t size)
{
    if (size == 0 || size > maxText) return false;
    // The frame length is in bytes. Accept printable ASCII and exactly the
    // six Norwegian letters supported by the display in canonical UTF-8.
    for (size_t i = 0; i < size;) {
        const uint8_t ch = data[i++];
        if (ch >= 32 && ch <= 126) continue;
        if (ch != 0xc3 || i == size) return false;
        switch (data[i++]) {
            case 0x85: case 0x86: case 0x98:  // Å Æ Ø
            case 0xa5: case 0xa6: case 0xb8:  // å æ ø
                break;
            default:
                return false;
        }
    }
    return true;
}

// Runs in the Wi-Fi task. Only a short bounded copy is allowed here.
void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int length)
{
    if (!info || !info->src_addr || !info->des_addr || !data ||
        length <= static_cast<int>(sizeof(Header)) ||
        length > static_cast<int>(sizeof(Header) + maxText)) return;
    Header h;
    std::memcpy(&h, data, sizeof(h));
    if ((h.tag & 0x3f) != dataTag || h.length != length - sizeof(h) ||
        !h.flags.broadcast || h.flags.security || h.flags.group ||
        std::memcmp(h.destination, broadcast, 6) || std::memcmp(info->des_addr, broadcast, 6) ||
        std::memcmp(h.source, info->src_addr, 6) || !printable(data + sizeof(h), h.length)) return;
    const TickType_t now = xTaskGetTickCount();
    portENTER_CRITICAL(&lock);
    auto* q = inbox;
    if (q && std::memcmp(h.source, local, 6)) {
        bool duplicate = false;
        for (const auto& prev : q->seen) {
            if (prev.magic == h.flags.magic && !std::memcmp(prev.source, h.source, 6) &&
                now - prev.time < pdMS_TO_TICKS(2000)) duplicate = true;
        }
        if (!duplicate) {
            auto& record = q->seen[q->cursor++ % 8];
            std::memcpy(record.source, h.source, 6);
            record.magic = h.flags.magic;
            record.time = now;
            auto* dst = q->lines[(q->first + q->count) % Inbox::depth];
            std::memcpy(dst, data + sizeof(h), h.length);
            dst[h.length] = 0;
            if (q->count < Inbox::depth) ++q->count;
            else q->first = (q->first + 1) % Inbox::depth;
        }
    }
    portEXIT_CRITICAL(&lock);
}

}  // namespace

int channel()
{
    uint8_t primary = 0;
    wifi_second_chan_t secondary;
    if (!initialized || esp_wifi_get_channel(&primary, &secondary) != ESP_OK) return 0;
    return primary;
}

bool start()
{
    if (initialized) return true;
    auto& hal = GetHAL();
    hal.wifiInit();
    // V0.3 Chat keeps its receiver running after its window closes.
    hal.espNowDeinit();
    uint8_t primary = 0;
    if (esp_wifi_get_channel(&primary, &savedSecondary) != ESP_OK ||
        esp_wifi_get_mac(WIFI_IF_STA, local) != ESP_OK || esp_now_init() != ESP_OK) return false;
    initialized = true;
    // Stay on the router's channel if connected. Two offline ADVs meet on 1.
    wifi_ap_record_t ap{};
    if (primary != 1 && esp_wifi_sta_get_ap_info(&ap) == ESP_ERR_WIFI_NOT_CONNECT) {
        if (esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
            stop();
            return false;
        }
        savedPrimary = primary;
    }
    if (esp_wifi_get_ps(&savedPower) == ESP_OK && savedPower != WIFI_PS_NONE)
        changedPower = esp_wifi_set_ps(WIFI_PS_NONE) == ESP_OK;

    esp_now_peer_info_t peer{};
    std::memcpy(peer.peer_addr, broadcast, 6);
    peer.ifidx = WIFI_IF_STA;
    if (esp_now_add_peer(&peer) != ESP_OK) {
        stop();
        return false;
    }
    auto* q = new (std::nothrow) Inbox{};
    portENTER_CRITICAL(&lock);
    inbox = q;
    portEXIT_CRITICAL(&lock);
    if (!q || esp_now_register_recv_cb(onReceive) != ESP_OK) {
        stop();
        return false;
    }
    return true;
}

void stop()
{
    if (!initialized) return;
    portENTER_CRITICAL(&lock);
    auto* q = inbox;
    inbox = nullptr;
    portEXIT_CRITICAL(&lock);
    esp_now_unregister_recv_cb();
    esp_now_deinit();
    delete q;
    if (changedPower) esp_wifi_set_ps(savedPower);
    if (savedPrimary) {
        wifi_ap_record_t ap{};
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_ERR_WIFI_NOT_CONNECT)
            esp_wifi_set_channel(savedPrimary, savedSecondary);
    }
    savedPrimary = 0;
    changedPower = initialized = false;
}

bool send(const char* message)
{
    if (!initialized || !message) return false;
    const size_t n = strnlen(message, maxText + 1);
    if (!printable(reinterpret_cast<const uint8_t*>(message), n)) return false;
    const int current = channel();
    if (!current) return false;
    Header h{};
    h.tag = dataTag;
    h.length = static_cast<uint8_t>(n);
    h.flags.magic = static_cast<uint16_t>(esp_random());
    h.flags.channel = current;
    h.flags.broadcast = true;
    h.flags.retransmit_count = 1;
    std::memcpy(h.destination, broadcast, 6);
    std::memcpy(h.source, local, 6);
    uint8_t frame[sizeof(h) + maxText];
    std::memcpy(frame, &h, sizeof(h));
    std::memcpy(frame + sizeof(h), message, n);
    return esp_now_send(broadcast, frame, sizeof(h) + n) == ESP_OK;
}

bool receive(char* out, std::size_t size)
{
    if (!out || size < 2) return false;
    bool found = false;
    portENTER_CRITICAL(&lock);
    if (inbox && inbox->count) {
        auto* text = inbox->lines[inbox->first];
        size_t n = std::strlen(text);
        if (n < size) {
            std::memcpy(out, text, n + 1);
            inbox->first = (inbox->first + 1) % Inbox::depth;
            --inbox->count;
            found = true;
        }
    }
    portEXIT_CRITICAL(&lock);
    return found;
}

}  // namespace adv::radio

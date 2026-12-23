#include "services.h"
#include "live_request.h"
#include "proof.h"
#include <algorithm>
#include <cstring>
#include <ctime>
#include <strings.h>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif

namespace adv {
namespace {
constexpr size_t limitDefault = 12288;
bool permitted(const char* url)
{
    if (!url || strncmp(url, "https://", 8) || strnlen(url, 1025) > 1024) return false;
    for (auto p = url; *p; ++p)
        if (static_cast<unsigned char>(*p) <= 32 || *p == '\\' || *p == '#' || *p == 127) return false;
    auto slash = strchr(url + 8, '/');
    if (!slash || slash - url > 55) return false;
    const std::string host(url + 8, slash - (url + 8));
    if (host == "aamio.at" || host == "board.aamio.at" || host == "api.verifyum.com") return true;
    if (host.size() != 39 || host.compare(26, 13, ".verifyum.com") != 0) return false;
    char id[27] = {};
    return proofId(host.substr(0, 26).c_str(), id) && host.compare(0, 26, id) == 0
        && strcmp(slash, "/.well-known/verifyum.json") == 0;
}

esp_err_t header(esp_http_client_event_t* e)
{
    if (e->event_id == HTTP_EVENT_ON_HEADER && e->header_key && e->header_value
        && !strcasecmp(e->header_key, "Location") && strnlen(e->header_value, 513) <= 512)
        static_cast<Response*>(e->user_data)->location = e->header_value;
    return ESP_OK;
}
#if defined(ESP_PLATFORM) || defined(ADV_LIVE_HTTP_TEST)
struct LiveBody {
    std::string data;
    bool invalid = false;
    bool complete = false;
};
esp_err_t receiveLive(esp_http_client_event_t* e)
{
    auto& live = *static_cast<LiveBody*>(e->user_data);
    if (e->event_id == HTTP_EVENT_HEADERS_SENT) {
        // Keep the original TLS deadline. Yield often during a long poll,
        // so the worker can hand control back to a foreground action.
        if (esp_http_client_set_timeout_ms(e->client, 240) != ESP_OK) live.invalid = true;
    } else if (e->event_id == HTTP_EVENT_ON_DATA && !live.invalid && e->data_len) {
        const size_t n = static_cast<size_t>(e->data_len);
        auto& data = live.data;
        if (!e->data || n > limitDefault - data.size() || memchr(e->data, 0, n) ||
            (data.capacity() < data.size() + n &&
             heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < 2 * (data.size() + n) + 1024)) {
            live.invalid = true;
        } else {
            data.append(static_cast<const char*>(e->data), n);
        }
    } else if (e->event_id == HTTP_EVENT_ON_FINISH) {
        live.complete = esp_http_client_is_complete_data_received(e->client);
    }
    return ESP_OK;
}
#endif
struct Client {
    esp_http_client_handle_t h;
    ~Client() { if (h) esp_http_client_cleanup(h); }
};
}  // namespace

bool request(const char* method, const char* url, const char* body, Response& out, int timeout,
             const char* n1, const char* v1, const char* n2, const char* v2, const char* n3, const char* v3)
{
    out = {};
    if (!method || cancelled() || !permitted(url) || time(nullptr) < 1704067200 ||
        heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < 18500) return false;
    // The board descriptor exceeded 12 KiB on 2026-12-19. Allow growth only here.
    const bool descriptor = !strcmp(method, "GET") &&
        !strcmp(url, "https://board.aamio.at/.well-known/aamio-board.json");
    const size_t limit = descriptor ? 16384 : limitDefault;
    esp_http_client_config_t config = {};
    config.url = url;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.disable_auto_redirect = true;
    config.event_handler = header;
    config.user_data = &out;
    config.timeout_ms = std::min(30000, std::max(1500, timeout));
    config.buffer_size = 1024;
    config.buffer_size_tx = 1536;
    if (!strcmp(method, "POST")) config.method = HTTP_METHOD_POST;
    else if (!strcmp(method, "DELETE")) config.method = HTTP_METHOD_DELETE;
    else if (!strcmp(method, "PUT")) config.method = HTTP_METHOD_PUT;
    else if (!strcmp(method, "GET")) config.method = HTTP_METHOD_GET;
    else return false;
#if defined(ESP_PLATFORM) || defined(ADV_LIVE_HTTP_TEST)
    LiveBody live;
    if (liveRequest) {
        if (config.method != HTTP_METHOD_POST && config.method != HTTP_METHOD_GET) return false;
        config.is_async = true;
        config.event_handler = receiveLive;
        config.user_data = &live;
    }
#endif
    Client client{esp_http_client_init(&config)};
    auto h = client.h;
    if (!h) return false;
    const int bytes = body ? strnlen(body, limitDefault + 1) : 0;
    if (bytes > static_cast<int>(limitDefault)) return false;
#if defined(ESP_PLATFORM) || defined(ADV_LIVE_HTTP_TEST)
    if (liveRequest && body && esp_http_client_set_post_field(h, body, bytes) != ESP_OK) return false;
#endif
    auto set = [h](const char* key, const char* value) {
        if (!key && !value) return true;
        return key && value && !strpbrk(key, " \t:\r\n") && !strpbrk(value, "\r\n")
            && esp_http_client_set_header(h, key, value) == ESP_OK;
    };
    if (!set("Accept", "application/json") || !set("Connection", "close")
        || (body && !set("Content-Type", "application/json"))
        || !set(n1,v1) || !set(n2,v2) || !set(n3,v3)) return false;
    const auto deadline = esp_timer_get_time() + (int64_t)config.timeout_ms * 1000;
    auto expired = [deadline] { return cancelled() || esp_timer_get_time() >= deadline; };
#if defined(ESP_PLATFORM) || defined(ADV_LIVE_HTTP_TEST)
    if (liveRequest) {
#ifdef ESP_PLATFORM
        // IDF 5.4 logs each expected EAGAIN before headers as a warning.
        // Limit the HTTP client tag to errors for this long poll only.
        struct PollLog {
            esp_log_level_t saved = esp_log_level_get("HTTP_CLIENT");
            PollLog() { if (saved > ESP_LOG_ERROR) esp_log_level_set("HTTP_CLIENT", ESP_LOG_ERROR); }
            ~PollLog() { if (saved > ESP_LOG_ERROR) esp_log_level_set("HTTP_CLIENT", saved); }
        } log;
#endif
        while (!expired()) {
            const esp_err_t step = esp_http_client_perform(h);
            if (expired() || live.invalid) return false;
            if (step == ESP_ERR_HTTP_EAGAIN) {
                if (!waitMs(20)) return false;
                continue;
            }
            if (step != ESP_OK) return false;
            const int status = esp_http_client_get_status_code(h);
            if (status < 100 || (status >= 300 && status < 400)) return false;
            if (!live.complete && status != 204 && status != 205) return false;
            out.status = status;
            out.body.swap(live.data);
            return true;
        }
        return false;
    }
#endif
    if (cancelled() || esp_http_client_open(h, bytes) != ESP_OK) return false;
    if (expired() || (bytes && esp_http_client_write(h, body, bytes) != bytes) || expired()) return false;
    auto length = esp_http_client_fetch_headers(h);
    if (expired()) return false;
    out.status = esp_http_client_get_status_code(h);
    if (out.status < 100 || length > (int64_t)limit || length < 0) return false;
    if (out.status >= 300 && out.status < 400) return true;
    if (out.status == 204 || out.status == 205) return true;
    if (length > 0) {
        if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < static_cast<size_t>(length) + 1024) return false;
        out.body.reserve(length);
    }
    char chunk[512];
    // A short reply may already be complete in the HTTP parser. Drain the
    // cached body even when no more network reads are needed.
    for (;;) {
        if (cancelled() || esp_timer_get_time() > deadline) return false;
        int n = esp_http_client_read(h, chunk, sizeof(chunk));
        if (expired()) return false;
        if (n < 0 || (n == 0 && !esp_http_client_is_complete_data_received(h))) return false;
        if (n == 0) break;
        if (out.body.size() + n > limit || memchr(chunk, 0, n)) return false;
        if (out.body.capacity() < out.body.size() + n &&
            heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < 2 * (out.body.size() + n) + 1024) return false;
        out.body.append(chunk, n);
        if (length > 0 && out.body.size() == static_cast<size_t>(length)) break;
    }
    return !cancelled() && esp_http_client_is_complete_data_received(h) &&
           (!length || static_cast<size_t>(length) == out.body.size());
}
}  // namespace adv

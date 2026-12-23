#pragma once
#include <string>
#include <cstdint>

namespace adv {
struct Result {
    bool ok = false;
    char text[1537] = {};
    char detail[100] = {};
    char proofId[27] = {};
    bool proofPending = false;
    bool textChanged = false;
    uint32_t cardUntil = 0;  // Verified CZ01 only, never a typed address.
};
struct Response {
    int status = 0;
    std::string body, location;
};

bool request(const char* method, const char* url, const char* body, Response& r,
             int timeoutMs = 14000, const char* extraName = nullptr, const char* extraValue = nullptr,
             const char* extraName2 = nullptr, const char* extraValue2 = nullptr,
             const char* extraName3 = nullptr, const char* extraValue3 = nullptr);
bool cancelled();
void progress(const char* stage);
bool waitMs(unsigned ms);
void ask(const char* question, Result& out);
void board(const char* filter, Result& out);
}  // namespace adv

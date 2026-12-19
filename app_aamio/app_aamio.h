#pragma once
#include <mooncake.h>
#include <cstdint>

class AppAamio : public mooncake::AppAbility {
public:
    AppAamio();
    ~AppAamio() override;
    void onOpen() override;
    void onRunning() override;
    void onClose() override;
private:
    struct Panel;
    Panel* ui = nullptr;
    bool closing = false;
};

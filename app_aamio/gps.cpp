// SPDX-License-Identifier: MIT
#include "gps.h"

#include <cstdio>
#include <driver/uart.h>
#include <hal.h>

namespace adv::gps {
namespace {

bool valid(const RawDegrees& value, unsigned limit)
{
    return value.billionths < 1000000000u &&
           (value.deg < limit || (value.deg == limit && value.billionths == 0));
}

bool snapshot(RawDegrees& lat, RawDegrees& lon)
{
    // V0.3 starts UART2 only when the factory app has detected a Cap.
    // Never probe or reset the radio just to decide whether to show a key.
    if (!uart_is_driver_installed(UART_NUM_2)) return false;
    auto& cap = GetHAL().capLora868;
    auto* gps = cap.borrowGPS();
    if (!gps) return false;
    auto location = gps->location;
    cap.returnGPS();
    if (!location.isValid() || location.age() >= 5000) return false;
    lat = location.rawLat();
    lon = location.rawLng();
    return valid(lat, 90) && valid(lon, 180);
}

unsigned scaled(const RawDegrees& v)
{
    return v.deg * 100000u + (v.billionths + 5000u) / 10000u;
}

}  // namespace

bool available()
{
    RawDegrees lat, lon;
    return snapshot(lat, lon);
}

bool position(char* out, std::size_t size)
{
    if (!out || !size) return false;
    out[0] = 0;
    RawDegrees lat, lon;
    if (!snapshot(lat, lon)) return false;
    unsigned a = scaled(lat), b = scaled(lon);
    const int n = std::snprintf(out, size, "geo:%s%u.%05u,%s%u.%05u",
                                (lat.negative && a) ? "-" : "", a / 100000, a % 100000,
                                (lon.negative && b) ? "-" : "", b / 100000, b % 100000);
    if (n > 0 && static_cast<std::size_t>(n) < size) return true;
    out[0] = 0;
    return false;
}

}  // namespace adv::gps

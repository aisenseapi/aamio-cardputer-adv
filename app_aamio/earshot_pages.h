#pragma once
#include <cstdlib>
#include <cstddef>

namespace earshot {
// Keep the original sample count. Smaller allocations can use the gaps left
// between active Wi-Fi, display and audio buffers on the ADV.
template<std::size_t Count>
class SampleRing {
    static constexpr std::size_t perPage=512;
    static_assert(Count%perPage==0);
    float* pages[Count/perPage]={};
public:
    SampleRing()=default;
    SampleRing(const SampleRing&)=delete;
    SampleRing& operator=(const SampleRing&)=delete;
    ~SampleRing() { release(); }
    void release() {
        for (auto& page:pages) { std::free(page); page=nullptr; }
    }
    bool allocate() {
        release();
        for (auto& page:pages) {
            page=static_cast<float*>(std::malloc(perPage*sizeof(float)));
            if (!page) { release(); return false; }
        }
        return true;
    }
    float& operator[](std::size_t index) { return pages[index/perPage][index%perPage]; }
    float operator[](std::size_t index) const { return pages[index/perPage][index%perPage]; }
};
} // namespace earshot

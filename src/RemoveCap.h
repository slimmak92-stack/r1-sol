#pragma once

#include <cstdint>
#include <cstring>

namespace rbcap {

constexpr int kCap = 8192;
constexpr int kSampCap = 1000;

struct Entry { int32_t model; float x, y, z, r; };
static_assert(sizeof(Entry) == 20, "samp's entry is 20 bytes");

enum class SampList { Add, Held, Full, Broken };

inline SampList SampListDecide(const Entry* list, int count, const Entry& e) {
    if (count < 0 || count > kSampCap) return SampList::Broken;
    for (int i = 0; i < count; i++)
        if (std::memcmp(&list[i], &e, sizeof e) == 0) return SampList::Held;
    return count >= kSampCap ? SampList::Full : SampList::Add;
}

void Install(uintptr_t sampBase, void (*log)(const char* line));
void Reset();

int Cap();
const char* How();

}

#pragma once
#include <cstddef>
#include <cstdint>

namespace sampchunk {

struct Stream { const uint8_t* data; uint32_t pos, len; uint8_t end; };
constexpr size_t kChunkSize = 4, kChunkStream = 0xC;

inline bool Cut(Stream& parent, Stream& chunk, uint32_t& size) {
    const uintptr_t at = reinterpret_cast<uintptr_t>(chunk.data) - reinterpret_cast<uintptr_t>(parent.data);
    const uint32_t left = at <= parent.len ? parent.len - static_cast<uint32_t>(at) : 0;
    if (chunk.len <= left) return false;
    chunk.len = size = left;
    parent.pos = parent.len;
    parent.end = 1;
    return true;
}

}

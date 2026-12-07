#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace xd3d {
// A page shared with another resource covers only this texture's slice.
template<class Stamp, class Hash>
bool check_texture_pages(std::vector<uint32_t> &hashes, const uint8_t *data, uint32_t phys,
                         uint32_t bytes, uint32_t since, bool seed, Stamp stamp, Hash hash, uint32_t &read)
{
    const uint32_t count = bytes ? uint32_t(((phys & 4095) + uint64_t(bytes) + 4095) >> 12) : 0;
    seed = seed || hashes.size() != count;
    if (seed) hashes.resize(count);
    bool changed = false;
    for (uint32_t i = 0, offset = 0; offset < bytes; ++i) {
        const uint32_t address = phys + offset;
        const uint32_t size = std::min(bytes-offset, 4096u-(address & 4095));
        if (seed || stamp(address,size) > since) {
            const uint32_t value = hash(data+offset,size);
            if (!seed && hashes[i] != value) changed = true;
            hashes[i] = value;
            read += size;
        }
        offset += size;
    }
    return changed;
}
}

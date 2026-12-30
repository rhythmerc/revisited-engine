#include "render/weld.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace gt3r::render {

Welded welded(std::span<const std::byte> corners, std::size_t stride, std::size_t ignore_from, std::size_t ignore_to) {
    Welded out;
    const std::size_t count = stride ? corners.size() / stride : 0;
    if (!count) return out;
    ignore_to = std::min(ignore_to, stride), ignore_from = std::min(ignore_from, ignore_to);
    out.indices.reserve(count);
    std::vector<std::uint32_t> table(std::bit_ceil(count * 2), ~0u); // open addressing: vertices' numbers
    std::vector<std::byte> one(stride);
    for (std::size_t c = 0; c < count; c++) {
        std::memcpy(one.data(), &corners[c * stride], stride);
        std::fill(one.begin() + std::ptrdiff_t(ignore_from), one.begin() + std::ptrdiff_t(ignore_to), std::byte{});
        std::uint64_t h = 0xcbf29ce484222325ull;
        for (std::size_t at = 0; at < stride; at += 8) {
            std::uint64_t part = 0;
            std::memcpy(&part, &one[at], std::min<std::size_t>(8, stride - at));
            h = (h ^ part) * 0x9e3779b97f4a7c15ull, h ^= h >> 32;
        }
        std::size_t slot = std::size_t(h) & (table.size() - 1);
        while (table[slot] != ~0u && std::memcmp(&out.vertices[table[slot] * stride], one.data(), stride) != 0) slot = (slot + 1) & (table.size() - 1);
        if (table[slot] == ~0u) table[slot] = std::uint32_t(out.vertices.size() / stride), out.vertices.insert(out.vertices.end(), one.begin(), one.end());
        out.indices.push_back(table[slot]);
    }
    return out;
}

} // namespace gt3r::render

#pragma once

// An index buffer for a mesh that has none: corners whose bytes are the same become one, so that a GPU works each out once.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace gt3r::render {

struct Welded {
    std::vector<std::byte> vertices; // `stride` bytes each, the ignored ones 0; in the order they are first drawn
    std::vector<std::uint32_t> indices; // as many as there were corners
};

// `corners`: whole vertices of `stride` bytes, in the order they are drawn. The bytes [ignore_from, ignore_to) of each do not count:
// what no shader reads.
Welded welded(std::span<const std::byte> corners, std::size_t stride, std::size_t ignore_from = 0, std::size_t ignore_to = 0);

} // namespace gt3r::render

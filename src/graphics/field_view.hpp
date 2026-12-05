#pragma once

#include <array>
#include <cstdint>

namespace gpu { struct Image; }

namespace graphics {
struct FieldDomain {
    std::array<uint32_t, 3> dimensions{};
    std::array<float, 3> origin{};
    float spacing{};
};

// Borrowed simulation texture. Its owner outlives GPU submission.
struct FieldView {
    gpu::Image* image{};
    FieldDomain domain;
    uint64_t version{};
};
}

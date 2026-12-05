#pragma once
#include "graphics/field_view.hpp"

namespace simulation {
struct SmokeParameters {
    std::array<float, 3> center{}; // World-space center; +Y is up.
    float radius{};
    // Rates are per simulated second; buoyancy is acceleration per heat unit.
    float density_rate = 3.0f;
    float heat_rate = 4.0f;
    float cooling = 0.6f;
    float dissipation = 0.2f;
    float buoyancy = 1.0f;
    bool enabled = true;
};
SmokeParameters smoke_parameters(const graphics::FieldDomain&);
}

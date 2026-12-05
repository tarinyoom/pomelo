#pragma once

#include "graphics/gpu.hpp"
#include "graphics/initial_conditions.hpp"
#include "graphics/smoke.hpp"

#include <span>
#include <vector>

namespace simulation {
inline constexpr float timestep = 1.0f / 60;
struct PressureSettings {
    uint32_t iterations{64};
    float omega{2.0f / 3.0f};
    float absolute_tolerance{1e-5f};
    float relative_tolerance{1e-3f};
};
struct PressureDiagnostics {
    float mean_divergence{}, rhs_rms{}, mean_pressure{}, residual_rms{};
    bool finite{};
};
bool pressure_converged(const PressureDiagnostics&, const PressureSettings& = {});

struct Solver {
    std::array<gpu::Image, 2> density, velocity, temperature, pressure;
    gpu::Image divergence; // Final corrected velocity divergence after each step.
    graphics::FieldDomain domain;
    uint32_t current{}, pressure_current{};
    uint64_t submitted_steps{};

    gpu::ComPtr<ID3D12DescriptorHeap> descriptors;
    gpu::ComPtr<ID3D12RootSignature> layout;
    gpu::ComPtr<ID3D12PipelineState> advect, smoke, differentiate, jacobi, reduce,
        statistics_pipeline, normalize, project;
    gpu::Image partials, statistics, zero_pressure, zero_statistics;
    std::vector<gpu::Image> readbacks;
    std::vector<std::array<float, 3>> sources;
    SmokeParameters smoke_parameters;
    PressureSettings pressure_settings;
    uint32_t descriptor_size{}, groups{};
};

// Records initial uploads on the caller's open direct command list.
void create_solver(Solver&, gpu::Device&, const InitialConditions&, const SmokeParameters&,
    std::span<const std::array<float, 3>>, uint32_t pressure_iterations = 64, uint32_t frame_slots = 1);
// Records one complete fixed timestep. Submit before attempting another frame or exposing the output.
void step_solver(Solver&, gpu::Device&, uint32_t frame_slot = 0);
// Read only after the GPU completes the command list that used the selected slot.
PressureDiagnostics read_pressure_diagnostics(const Solver&, uint32_t frame_slot = 0);
}

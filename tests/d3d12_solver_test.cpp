// A uniform, one-cell-per-step flow has an exact periodic tracer translation
// and zero pressure. Run two steps in flight to exercise reuse and slot fences.
#include "graphics/solver.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

int main() {
    try {
        wchar_t warp[2]{};
        gpu::Device device(GetEnvironmentVariableW(L"POMELO_WARP", warp, 2) == 1 && warp[0] == L'1');
        simulation::Solver solver;
        constexpr uint32_t n = 8;
        constexpr float h = 0.25f;
        auto initial = simulation::smoke_initial_conditions({n, n, n}, {-1, -1, -1}, h);
        const float speed = h / simulation::timestep;
        initial.density.values[0] = 1.0f;
        initial.temperature[0] = 0.5f;
        for (auto& value : initial.velocity) value = {speed, 0, 0, 0};
        auto smoke = simulation::smoke_parameters({{n, n, n}, {-1, -1, -1}, h});
        smoke.enabled = false;
        smoke.dissipation = smoke.cooling = smoke.buoyancy = 0;

        try {
            device.begin(0);
            simulation::create_solver(solver, device, initial, smoke, {}, 3, 2);
            device.submit();
            for (uint32_t slot = 0; slot < 2; ++slot) {
                device.begin(slot);
                simulation::step_solver(solver, device, slot);
                device.submit();
            }
            device.wait_idle();
            device.check_debug_messages();
            for (uint32_t slot = 0; slot < 2; ++slot) {
                const auto d = simulation::read_pressure_diagnostics(solver, slot);
                if (!d.finite || std::abs(d.residual_rms) > 1e-6f || std::abs(d.rhs_rms) > 1e-6f)
                    throw std::runtime_error("Uniform velocity generated pressure or divergence");
            }
            if (solver.current != 0 || solver.pressure_current != 1 || solver.submitted_steps != 2)
                throw std::runtime_error("Incorrect ping-pong parity");
            auto check_scalar = [&](gpu::Image& field, float marker) {
                const auto bytes = gpu::read_texture(device, field, sizeof(float));
                if (bytes.size() != n * n * n * sizeof(float))
                    throw std::runtime_error("Unexpected field readback size");
                for (size_t i = 0; i < n * n * n; ++i) {
                    float value{};
                    std::memcpy(&value, bytes.data() + i * sizeof(float), sizeof(float));
                    if (!std::isfinite(value) || std::abs(value - (i == 2 ? marker : 0)) > 1e-5f)
                        throw std::runtime_error("Incorrect uniform-flow field");
                }
            };
            check_scalar(solver.density[solver.current], 1.0f);
            check_scalar(solver.temperature[solver.current], 0.5f);
            check_scalar(solver.pressure[solver.pressure_current], 0.0f);
            check_scalar(solver.divergence, 0.0f);
            device.check_debug_messages();
        } catch (...) {
            try { device.wait_idle(); } catch (...) {}
            throw;
        }
        std::puts("D3D12 solver: two-step periodic transport and pressure sanity passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "D3D12 solver test: %s\n", error.what());
        return 1;
    }
}

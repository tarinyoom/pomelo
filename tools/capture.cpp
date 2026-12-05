// Deterministic, surface-free capture using the application's D3D12 solver and renderer.
#include "application/input_deck.hpp"
#include "graphics/solver.hpp"
#include "graphics/volume_view.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
uint32_t integer(std::string_view text, const char* label, uint32_t minimum, uint32_t maximum) {
    uint32_t value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < minimum || value > maximum)
        throw std::invalid_argument(std::string(label) + ": expected integer in [" +
            std::to_string(minimum) + ", " + std::to_string(maximum) + "]");
    return value;
}
bool requested(const wchar_t* name) {
    wchar_t value[2]{};
    return GetEnvironmentVariableW(name, value, 2) == 1 && value[0] == L'1';
}
void write_ppm(const std::filesystem::path& filename, uint32_t width, uint32_t height,
               const std::vector<unsigned char>& image) {
    std::ofstream output(filename, std::ios::binary);
    output << "P6\n" << width << ' ' << height << "\n255\n";
    for (size_t i = 0; i < image.size(); i += 4)
        output.write(reinterpret_cast<const char*>(image.data() + i), 3);
    output.close();
    if (!output) throw std::runtime_error("Cannot write capture: " + filename.string());
}
void write_field(gpu::Device& gpu, gpu::Image& image, unsigned channels,
                 const char* filename, const char* field_name) {
    const auto bytes = gpu::read_texture(gpu, image, channels * sizeof(float));
    const auto path = std::string(filename) + "." + field_name + ".f32";
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!output) throw std::runtime_error("Cannot write field: " + path);
}
void capture(const application::Settings& deck, uint32_t frames, const char* filename,
             uint32_t width, uint32_t height, uint32_t checkpoint_interval) {
    const auto domain = simulation::smoke_domain();
    application::validate_settings(deck, domain);
    const auto initial = application::make_initial_conditions(deck, domain);
    const auto smoke = application::make_smoke_parameters(deck, domain);
    const graphics::OrbitCamera camera{deck.camera_yaw, deck.camera_pitch, deck.camera_zoom};
    gpu::Device gpu(requested(L"POMELO_WARP"));
    DXGI_ADAPTER_DESC1 adapter{};
    gpu::check(gpu.adapter->GetDesc1(&adapter), "Describe capture adapter");
    std::printf("GPU: %ls\n", adapter.Description);
    std::printf("D3D12 debug layer: %s\n", gpu.debug_messages ? "enabled" : "unavailable");
    std::printf("Pressure iterations per step: %u\n", deck.pressure_iterations);

    // Keep the resources alive while waiting on a submitted command list, even if
    // a readback, diagnostic check, or file write fails later.
    simulation::Solver solver;
    graphics::VolumePipeline pipeline;
    gpu::Image target;
    gpu::ComPtr<ID3D12DescriptorHeap> heap;
    try {
        gpu.begin(0);
        simulation::create_solver(solver, gpu, initial, smoke, deck.sources, deck.pressure_iterations);
        const std::array fields{&solver.density[0], &solver.density[1]};
        graphics::create_volume_pipeline(pipeline, gpu, fields);
        target = gpu::texture(gpu, width, height, 0, graphics::volume_format, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        const D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
        gpu::check(gpu.device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)), "Create capture RTV heap");
        const auto rtv = heap->GetCPUDescriptorHandleForHeapStart();
        gpu.device->CreateRenderTargetView(target.resource.Get(), nullptr, rtv);
        gpu.submit();
        const auto draw = [&] {
            gpu::transition(gpu, target, D3D12_RESOURCE_STATE_RENDER_TARGET);
            graphics::record_volume_view(pipeline, gpu,
                {&solver.density[solver.current], solver.domain, solver.submitted_steps},
                rtv, width, height, camera, deck.domain_box_opacity);
        };
        for (uint32_t frame = 1; frame <= frames; ++frame) {
            gpu.begin(0);
            simulation::step_solver(solver, gpu);
            const bool checkpoint = checkpoint_interval && frame % checkpoint_interval == 0;
            if (frame == frames || checkpoint) draw();
            gpu.submit();
            gpu.wait(gpu.last_signal);
            gpu.check_debug_messages();
            const auto diagnostics = simulation::read_pressure_diagnostics(solver);
            if (!diagnostics.finite) throw std::runtime_error("Simulation produced nonfinite pressure diagnostics");
            if (checkpoint && frame != frames) {
                const std::filesystem::path output(filename);
                char suffix[32];
                std::snprintf(suffix, sizeof(suffix), "-frame%06u", frame);
                const auto path = output.parent_path() / (output.stem().string() + suffix + output.extension().string());
                const auto pixels = gpu::read_texture(gpu, target, 4);
                gpu.check_debug_messages();
                write_ppm(path, width, height, pixels);
                std::printf("Saved checkpoint %s\n", path.string().c_str());
            }
            if (frame % 30 == 0 || frame == frames) {
                std::printf("Frame %u/%u, t=%.6f s, pressure residual=%.7g, RHS RMS=%.7g\n",
                    frame, frames, frame * double(simulation::timestep), diagnostics.residual_rms, diagnostics.rhs_rms);
                std::fflush(stdout);
            }
        }
        if (!frames) {
            gpu.begin(0);
            draw();
            gpu.submit();
            std::puts("Initial state, t=0 s");
        }
        const auto pixels = gpu::read_texture(gpu, target, 4);
        if (requested(L"POMELO_DUMP_FIELDS")) {
            write_field(gpu, solver.density[solver.current], 1, filename, "density");
            write_field(gpu, solver.temperature[solver.current], 1, filename, "temperature");
            write_field(gpu, solver.velocity[solver.current], 4, filename, "velocity");
            write_field(gpu, solver.pressure[solver.pressure_current], 1, filename, "pressure");
            write_field(gpu, solver.divergence, 1, filename, "divergence");
        }
        gpu.check_debug_messages();
        write_ppm(filename, width, height, pixels);
        std::printf("Saved %s (%u x %u)\n", filename, width, height);
    } catch (...) {
        try { gpu.wait_idle(); } catch (...) {}
        throw;
    }
}
}

int main(int argc, char** argv) {
    constexpr const char* usage = "Usage: pomelo_capture <input.json> <frames> <output.ppm> [width height [checkpoint_interval]]";
    if (argc == 2 && (std::string_view(argv[1]) == "--help" || std::string_view(argv[1]) == "-h")) {
        std::puts(usage);
        return 0;
    }
    try {
        if (argc != 4 && argc != 6 && argc != 7) throw std::invalid_argument(usage);
        const auto frames = integer(argv[2], "frames", 0, 1000000);
        const auto width = argc >= 6 ? integer(argv[4], "width", 1, 8192) : 1280;
        const auto height = argc >= 6 ? integer(argv[5], "height", 1, 8192) : 960;
        const auto checkpoint_interval = argc == 7 ? integer(argv[6], "checkpoint_interval", 1, 1000000) : 0;
        capture(application::load_input_deck(argv[1]), frames, argv[3], width, height, checkpoint_interval);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "pomelo_capture: %s\n", error.what());
        return 1;
    }
}

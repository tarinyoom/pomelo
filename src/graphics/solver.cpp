#include "graphics/solver.hpp"

#include "advect_cs.hpp"
#include "divergence_cs.hpp"
#include "pressure_cs.hpp"
#include "pressure_normalize_cs.hpp"
#include "pressure_reduce_cs.hpp"
#include "pressure_statistics_cs.hpp"
#include "projection_cs.hpp"
#include "smoke_cs.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
using namespace simulation;
using gpu::Device;
using gpu::Image;

using gpu::check;

struct GridParameters {
    std::array<uint32_t, 3> dimensions;
    float coefficient;
};
struct SmokeConstants {
    std::array<uint32_t, 3> dimensions; float dt;
    std::array<float, 3> origin; float spacing;
    std::array<float, 3> center; float radius;
    float density_rate, heat_rate, cooling, dissipation, buoyancy;
    uint32_t phases;
};
struct PressureConstants {
    std::array<uint32_t, 3> dimensions;
    float inverse_dt, spacing_squared, omega;
    uint32_t groups, mode;
};
static_assert(sizeof(GridParameters) == 16 && offsetof(GridParameters, coefficient) == 12);
static_assert(sizeof(SmokeConstants) == 72 && offsetof(SmokeConstants, center) == 32 &&
    offsetof(SmokeConstants, density_rate) == 48 && offsetof(SmokeConstants, buoyancy) == 64);
static_assert(sizeof(PressureConstants) == 32 && offsetof(PressureConstants, omega) == 20 &&
    offsetof(PressureConstants, mode) == 28);

constexpr auto read_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto write_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr uint32_t table_width = 6; // t0..t2, then u0..u2.
constexpr uint32_t advect_set = 0, smoke_set = 2, divergence_set = 4,
                   pressure_set = 6, projection_set = 8, num_sets = 12;

void validate_smoke(const graphics::FieldDomain& domain, const SmokeParameters& p) {
    if (!std::isfinite(domain.spacing) || domain.spacing <= 0 ||
        !std::isfinite(p.radius) || p.radius < 2 * domain.spacing)
        throw std::invalid_argument("Smoke emitter must have a finite radius of at least two cells");
    for (size_t axis = 0; axis < 3; ++axis) {
        const double extent = double(domain.dimensions[axis]) * domain.spacing;
        if (!domain.dimensions[axis] || !std::isfinite(domain.origin[axis]) ||
            !std::isfinite(p.center[axis]) || p.center[axis] - double(p.radius) < domain.origin[axis] ||
            p.center[axis] + double(p.radius) > domain.origin[axis] + extent)
            throw std::invalid_argument("Smoke emitter must fit within the domain");
    }
    for (float rate : {p.density_rate, p.heat_rate, p.cooling, p.dissipation, p.buoyancy})
        if (!std::isfinite(rate) || rate < 0) throw std::invalid_argument("Invalid smoke rate");
}

void create_layout(Solver& s, Device& gpu) {
    const D3D12_DESCRIPTOR_RANGE ranges[] = {
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 3, 0, 0, 3},
    };
    D3D12_ROOT_PARAMETER parameters[2]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants = {0, 0, sizeof(SmokeConstants) / sizeof(uint32_t)};
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable = {2, ranges};
    const D3D12_ROOT_SIGNATURE_DESC desc{2, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    gpu::ComPtr<ID3DBlob> signature, errors;
    auto result = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1,
        signature.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(result) && errors)
        throw std::runtime_error(std::string(static_cast<const char*>(errors->GetBufferPointer()),
            errors->GetBufferSize()));
    check(result, "Serialize simulation root signature");
    check(gpu.device->CreateRootSignature(0, signature->GetBufferPointer(),
        signature->GetBufferSize(), IID_PPV_ARGS(s.layout.ReleaseAndGetAddressOf())),
        "Create simulation root signature");
}

template <size_t N>
gpu::ComPtr<ID3D12PipelineState> pipeline(Device& gpu, const Solver& s, const BYTE (&code)[N]) {
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = s.layout.Get();
    desc.CS = {code, N};
    gpu::ComPtr<ID3D12PipelineState> result;
    check(gpu.device->CreateComputePipelineState(&desc, IID_PPV_ARGS(result.GetAddressOf())),
        "Create simulation compute pipeline");
    return result;
}

void srv(Device& gpu, D3D12_CPU_DESCRIPTOR_HANDLE handle, const Image* image) {
    D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
    desc.Format = image ? image->format : DXGI_FORMAT_R32_FLOAT;
    desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
    desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    desc.Texture3D.MipLevels = 1;
    gpu.device->CreateShaderResourceView(image ? image->resource.Get() : nullptr, &desc, handle);
}

void uav(Device& gpu, D3D12_CPU_DESCRIPTOR_HANDLE handle, const Image* image, uint32_t elements) {
    D3D12_UNORDERED_ACCESS_VIEW_DESC desc{};
    if (elements != 0) {
        desc.Format = DXGI_FORMAT_UNKNOWN;
        desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        desc.Buffer.NumElements = elements;
        desc.Buffer.StructureByteStride = 4 * sizeof(float);
    } else {
        desc.Format = image ? image->format : DXGI_FORMAT_R32_FLOAT;
        desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        desc.Texture3D.WSize = image ? image->resource->GetDesc().DepthOrArraySize : 1;
    }
    gpu.device->CreateUnorderedAccessView(image ? image->resource.Get() : nullptr, nullptr, &desc, handle);
}

void table(Device& gpu, const Solver& s, uint32_t index, const std::array<const Image*, 3>& inputs,
    const std::array<const Image*, 3>& outputs, const std::array<uint32_t, 3>& elements = {}) {
    auto handle = s.descriptors->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += size_t(index) * table_width * s.descriptor_size;
    for (const auto* input : inputs) {
        srv(gpu, handle, input);
        handle.ptr += s.descriptor_size;
    }
    for (size_t i = 0; i < outputs.size(); ++i) {
        uav(gpu, handle, outputs[i], elements[i]);
        handle.ptr += s.descriptor_size;
    }
}

void bind(Device& gpu, const Solver& s, uint32_t index) {
    auto handle = s.descriptors->GetGPUDescriptorHandleForHeapStart();
    handle.ptr += uint64_t(index) * table_width * s.descriptor_size;
    gpu.list->SetComputeRootDescriptorTable(1, handle);
}

template <typename T> void constants(Device& gpu, const T& value) {
    gpu.list->SetComputeRoot32BitConstants(0, sizeof(T) / sizeof(uint32_t), &value, 0);
}

void dispatch_grid(Device& gpu, const Solver& s) {
    const auto& n = s.domain.dimensions;
    gpu.list->Dispatch((n[0] + 3) / 4, (n[1] + 3) / 4, (n[2] + 3) / 4);
}

void differentiate(Device& gpu, Solver& s, uint32_t index) {
    gpu::transition(gpu, s.velocity[index], read_state);
    gpu::transition(gpu, s.divergence, write_state);
    // The previous frame's post-projection divergence may still be in UAV state.
    gpu::uav_barrier(gpu, s.divergence);
    bind(gpu, s, divergence_set + index);
    constants(gpu, GridParameters{s.domain.dimensions, 1.0f / s.domain.spacing});
    gpu.list->SetPipelineState(s.differentiate.Get());
    dispatch_grid(gpu, s);
}

void solve_pressure(Device& gpu, Solver& s, Image& readback) {
    // Cold start the pressure pair and per-step diagnostics, as before. Both
    // zero sources are immutable and initialized once.
    for (auto& pressure : s.pressure) {
        gpu::transition(gpu, pressure, D3D12_RESOURCE_STATE_COPY_DEST);
        gpu.list->CopyResource(pressure.resource.Get(), s.zero_pressure.resource.Get());
    }
    gpu::transition(gpu, s.statistics, D3D12_RESOURCE_STATE_COPY_DEST);
    gpu.list->CopyBufferRegion(s.statistics.resource.Get(), 0, s.zero_statistics.resource.Get(), 0, 32);
    gpu::transition(gpu, s.statistics, write_state);
    gpu::transition(gpu, s.partials, write_state);
    gpu::transition(gpu, s.divergence, read_state);

    const float h = s.domain.spacing;
    PressureConstants p{s.domain.dimensions, 1.0f / timestep, h * h,
                        s.pressure_settings.omega, s.groups, 0};
    auto select = [&](uint32_t index) {
        gpu::transition(gpu, s.pressure[index], read_state);
        gpu::transition(gpu, s.pressure[1-index], write_state);
        bind(gpu, s, pressure_set + index);
    };
    auto reduction = [&](uint32_t mode, uint32_t index) {
        select(index);
        p.mode = mode;
        constants(gpu, p);
        gpu.list->SetPipelineState(s.reduce.Get());
        gpu.list->Dispatch(s.groups, 1, 1);
        gpu::uav_barrier(gpu, s.partials);
        gpu::uav_barrier(gpu, s.statistics);
        gpu.list->SetPipelineState(s.statistics_pipeline.Get());
        gpu.list->Dispatch(1, 1, 1);
        gpu::uav_barrier(gpu, s.partials);
        gpu::uav_barrier(gpu, s.statistics);
    };

    uint32_t index = 0;
    reduction(0, index);
    reduction(3, index); // Measure corrected RHS directly without subtracting squared means.
    gpu.list->SetPipelineState(s.jacobi.Get());
    for (uint32_t iteration = 0; iteration < s.pressure_settings.iterations; ++iteration) {
        select(index);
        dispatch_grid(gpu, s);
        index = 1 - index; // State transitions on the next bind order Jacobi reads and writes.
    }
    reduction(1, index);
    select(1-index); // Normalize the last Jacobi result via its writable binding.
    gpu.list->SetPipelineState(s.normalize.Get());
    dispatch_grid(gpu, s);
    reduction(2, index);

    gpu::transition(gpu, s.statistics, D3D12_RESOURCE_STATE_COPY_SOURCE);
    gpu.list->CopyBufferRegion(readback.resource.Get(), 0, s.statistics.resource.Get(), 0, 32);
    // Default-heap buffers decay after this submission. Keep the tracked
    // state in sync, and permit another step on this list if needed.
    gpu::transition(gpu, s.statistics, D3D12_RESOURCE_STATE_COMMON);
    gpu::transition(gpu, s.partials, D3D12_RESOURCE_STATE_COMMON);
    s.pressure_current = index;
}
}

SmokeParameters simulation::smoke_parameters(const graphics::FieldDomain& domain) {
    SmokeParameters p;
    p.radius = std::max(2 * domain.spacing,
        0.06f * std::min(domain.dimensions[0], domain.dimensions[2]) * domain.spacing);
    p.center = {domain.origin[0] + 0.5f * domain.dimensions[0] * domain.spacing,
        domain.origin[1] + p.radius + domain.spacing,
        domain.origin[2] + 0.5f * domain.dimensions[2] * domain.spacing};
    validate_smoke(domain, p);
    return p;
}

bool simulation::pressure_converged(const PressureDiagnostics& d, const PressureSettings& settings) {
    return d.finite && d.residual_rms <= settings.absolute_tolerance + settings.relative_tolerance * d.rhs_rms;
}

void simulation::create_solver(Solver& s, Device& gpu, const InitialConditions& initial,
    const SmokeParameters& smoke_parameters, std::span<const std::array<float, 3>> sources,
    uint32_t pressure_iterations, uint32_t frame_slots) {
    validate_initial_conditions(initial);
    s.domain = {initial.density.dimensions, initial.density.origin, initial.density.spacing};
    const float h2 = s.domain.spacing * s.domain.spacing;
    if (!pressure_iterations || !frame_slots || h2 <= 0 || !std::isfinite(h2) ||
        !std::isfinite(1 / h2))
        throw std::invalid_argument("Invalid pressure settings or domain");
    validate_smoke(s.domain, smoke_parameters);
    for (const auto& center : sources) {
        auto source = smoke_parameters;
        source.center = center;
        validate_smoke(s.domain, source);
    }
    const auto cells = initial.density.values.size();
    if ((cells + 1023) / 1024 > D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION)
        throw std::invalid_argument("Pressure reduction exceeds the dispatch limit");
    s.groups = static_cast<uint32_t>((cells + 1023) / 1024);
    s.pressure_settings.iterations = pressure_iterations;
    s.smoke_parameters = smoke_parameters;
    s.sources.assign(sources.begin(), sources.end());

    // The shader reads the typed RGBA velocity UAV during injection/projection.
    // RGBA32F is in the additional typed-load format group; check it explicitly.
    D3D12_FEATURE_DATA_FORMAT_SUPPORT format{DXGI_FORMAT_R32G32B32A32_FLOAT};
    check(gpu.device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &format, sizeof(format)),
        "Check RGBA32F support");
    if (!(format.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD))
        throw std::runtime_error("This adapter does not support typed RGBA32F UAV loads");

    const auto& n = s.domain.dimensions;
    auto texture = [&](DXGI_FORMAT format, const void* data, uint32_t texel_size) {
        auto image = gpu::texture(gpu, n[0], n[1], n[2], format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        gpu::upload_texture(gpu, image, data, texel_size);
        return image;
    };
    const std::vector<float> zero(cells);
    for (uint32_t i = 0; i < 2; ++i) {
        s.density[i] = texture(DXGI_FORMAT_R32_FLOAT, initial.density.values.data(), sizeof(float));
        s.velocity[i] = texture(DXGI_FORMAT_R32G32B32A32_FLOAT, initial.velocity.data(), sizeof(initial.velocity[0]));
        s.temperature[i] = texture(DXGI_FORMAT_R32_FLOAT, initial.temperature.data(), sizeof(float));
        s.pressure[i] = texture(DXGI_FORMAT_R32_FLOAT, zero.data(), sizeof(float));
    }
    s.divergence = texture(DXGI_FORMAT_R32_FLOAT, zero.data(), sizeof(float));
    s.zero_pressure = texture(DXGI_FORMAT_R32_FLOAT, zero.data(), sizeof(float));
    gpu::transition(gpu, s.zero_pressure, D3D12_RESOURCE_STATE_COPY_SOURCE);

    s.partials = gpu::buffer(gpu, uint64_t(s.groups) * 16, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    s.statistics = gpu::buffer(gpu, 32, D3D12_HEAP_TYPE_DEFAULT, write_state,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    s.zero_statistics = gpu::buffer(gpu, 32, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped{};
    const D3D12_RANGE no_reads{0, 0}, written{0, 32};
    check(s.zero_statistics.resource->Map(0, &no_reads, &mapped), "Map pressure zero buffer");
    std::memset(mapped, 0, 32);
    s.zero_statistics.resource->Unmap(0, &written);
    s.readbacks.resize(frame_slots);
    for (auto& result : s.readbacks)
        result = gpu::buffer(gpu, 32, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);

    const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
        num_sets * table_width, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    s.descriptor_size = gpu.device->GetDescriptorHandleIncrementSize(heap.Type);
    check(gpu.device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(s.descriptors.ReleaseAndGetAddressOf())),
        "Create simulation descriptor heap");
    for (uint32_t i = 0; i < 2; ++i) {
        const uint32_t j = 1-i;
        table(gpu, s, advect_set + i, {&s.density[i], &s.velocity[i], &s.temperature[i]},
            {&s.density[j], &s.velocity[j], &s.temperature[j]});
        table(gpu, s, smoke_set + i, {}, {&s.density[i], &s.velocity[i], &s.temperature[i]});
        table(gpu, s, divergence_set + i, {&s.velocity[i]}, {&s.divergence});
        table(gpu, s, pressure_set + i, {&s.divergence, &s.pressure[i]},
            {&s.pressure[j], &s.partials, &s.statistics}, {0, s.groups, 2});
        for (uint32_t k = 0; k < 2; ++k)
            table(gpu, s, projection_set + 2*i + k, {&s.pressure[k]}, {&s.velocity[i]});
    }
    create_layout(s, gpu);
    s.advect = pipeline(gpu, s, advect_cs);
    s.smoke = pipeline(gpu, s, smoke_cs);
    s.differentiate = pipeline(gpu, s, divergence_cs);
    s.jacobi = pipeline(gpu, s, pressure_cs);
    s.reduce = pipeline(gpu, s, pressure_reduce_cs);
    s.statistics_pipeline = pipeline(gpu, s, pressure_statistics_cs);
    s.normalize = pipeline(gpu, s, pressure_normalize_cs);
    s.project = pipeline(gpu, s, projection_cs);
}

void simulation::step_solver(Solver& s, Device& gpu, uint32_t frame_slot) {
    auto& readback = s.readbacks.at(frame_slot);
    const uint32_t old = s.current, next = 1-old;
    const auto& domain = s.domain;
    const GridParameters scaled_dt{domain.dimensions, timestep / domain.spacing};
    ID3D12DescriptorHeap* heaps[]{s.descriptors.Get()};
    gpu.list->SetDescriptorHeaps(1, heaps);
    gpu.list->SetComputeRootSignature(s.layout.Get());

    for (auto* pair : {&s.density, &s.velocity, &s.temperature}) {
        gpu::transition(gpu, (*pair)[old], read_state);
        gpu::transition(gpu, (*pair)[next], write_state);
    }
    bind(gpu, s, advect_set + old);
    constants(gpu, scaled_dt);
    gpu.list->SetPipelineState(s.advect.Get());
    dispatch_grid(gpu, s);

    bind(gpu, s, smoke_set + next);
    gpu.list->SetPipelineState(s.smoke.Get());
    const auto& p = s.smoke_parameters;
    const size_t dispatches = std::max(size_t{1}, s.sources.size());
    for (size_t i = 0; i < dispatches; ++i) {
        for (const auto* field : {&s.density[next], &s.velocity[next], &s.temperature[next]})
            gpu::uav_barrier(gpu, *field);
        const bool inject = p.enabled && !s.sources.empty();
        const uint32_t phases = (i == 0 ? 1u : 0u) | (i + 1 == dispatches ? 2u : 0u);
        constants(gpu, SmokeConstants{domain.dimensions, timestep, domain.origin, domain.spacing,
            s.sources.empty() ? p.center : s.sources[i], p.radius,
            inject ? p.density_rate : 0, inject ? p.heat_rate : 0,
            p.cooling, p.dissipation, p.buoyancy, phases});
        dispatch_grid(gpu, s);
    }

    differentiate(gpu, s, next);
    solve_pressure(gpu, s, readback);
    gpu::transition(gpu, s.velocity[next], write_state);
    bind(gpu, s, projection_set + 2*next + s.pressure_current);
    constants(gpu, scaled_dt);
    gpu.list->SetPipelineState(s.project.Get());
    dispatch_grid(gpu, s);

    // The exposed field is divergence of corrected velocity, not the input RHS.
    differentiate(gpu, s, next);
    s.current = next;
    ++s.submitted_steps;
}

PressureDiagnostics simulation::read_pressure_diagnostics(const Solver& s, uint32_t frame_slot) {
    const auto& readback = s.readbacks.at(frame_slot);
    void* mapped{};
    const D3D12_RANGE read{0, 32}, no_writes{0, 0};
    check(readback.resource->Map(0, &read, &mapped), "Map pressure diagnostics");
    float values[8]{};
    std::memcpy(values, mapped, sizeof(values));
    readback.resource->Unmap(0, &no_writes);
    bool finite = values[4] == 0;
    for (float value : values) finite = finite && std::isfinite(value);
    return {values[0], values[1], values[2], values[3], finite};
}

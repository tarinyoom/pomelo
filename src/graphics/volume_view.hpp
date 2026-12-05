#pragma once

#include "graphics/camera.hpp"
#include "graphics/field_view.hpp"
#include "graphics/gpu.hpp"

#include <span>

namespace graphics {
inline constexpr DXGI_FORMAT volume_format = DXGI_FORMAT_R8G8B8A8_UNORM;

// The fields are stable for the life of the solver. Their SRVs are populated
// once so multiple in-flight command lists never see a rewritten descriptor.
struct VolumePipeline {
    gpu::ComPtr<ID3D12RootSignature> root;
    gpu::ComPtr<ID3D12PipelineState> pipeline;
    gpu::ComPtr<ID3D12DescriptorHeap> heap;
    std::vector<gpu::Image*> fields;
    UINT descriptor_stride{};
};

void create_volume_pipeline(VolumePipeline&, gpu::Device&, std::span<gpu::Image* const>);
void record_volume_view(const VolumePipeline&, gpu::Device&, const FieldView&,
                        D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t width, uint32_t height,
                        const OrbitCamera&, float domain_box_opacity = 0, float signed_scale = 0);
}

#include "graphics/volume_view.hpp"
#include "cube_vs.hpp"
#include "cube_ps.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <climits>
#include <cstddef>
#include <stdexcept>

namespace {
// Matches the five float4 push-constant fields in the fragment shader.
struct Transform {
    std::array<float, 4> eye;
    std::array<float, 4> right;
    std::array<float, 4> up;
    std::array<float, 4> forward;
    std::array<float, 4> origin_spacing;
};
static_assert(offsetof(Transform, origin_spacing) == 64 && sizeof(Transform) == 80);

}

void graphics::create_volume_pipeline(VolumePipeline& view, gpu::Device& gpu,
                                      std::span<gpu::Image* const> fields) {
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    D3D12_ROOT_PARAMETER parameters[2]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants.Num32BitValues = sizeof(Transform) / 4;
    parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable = {1, &range};
    parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC root{};
    root.NumParameters = 2;
    root.pParameters = parameters;
    gpu::ComPtr<ID3DBlob> serialized;
    gpu::check(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, nullptr),
        "Serialize volume root signature");
    gpu::check(gpu.device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(),
        IID_PPV_ARGS(&view.root)), "Create volume root signature");

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = view.root.Get();
    pso.VS = {cube_vs, sizeof(cube_vs)};
    pso.PS = {cube_ps, sizeof(cube_ps)};
    D3D12_RENDER_TARGET_BLEND_DESC blend{};
    blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_ZERO;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso.BlendState.RenderTarget[0] = blend;
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.RasterizerState.DepthClipEnable = TRUE;
    pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    pso.DepthStencilState.FrontFace = pso.DepthStencilState.BackFace =
        {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
         D3D12_COMPARISON_FUNC_ALWAYS};
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = volume_format;
    pso.SampleDesc.Count = 1;
    gpu::check(gpu.device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&view.pipeline)), "Create volume pipeline");

    const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
        static_cast<UINT>(fields.size()), D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    gpu::check(gpu.device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&view.heap)), "Create volume descriptor heap");
    view.descriptor_stride = gpu.device->GetDescriptorHandleIncrementSize(heap.Type);
    auto handle = view.heap->GetCPUDescriptorHandleForHeapStart();
    for (auto* field : fields) {
        if (!field || field->format != DXGI_FORMAT_R32_FLOAT)
            throw std::invalid_argument("Volume view requires an R32 float field");
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = field->format;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture3D.MipLevels = 1;
        gpu.device->CreateShaderResourceView(field->resource.Get(), &srv, handle);
        handle.ptr += view.descriptor_stride;
        view.fields.push_back(field);
    }
}

void graphics::record_volume_view(const VolumePipeline& pipeline, gpu::Device& gpu,
    const FieldView& field, D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t width, uint32_t height,
    const OrbitCamera& camera, float domain_box_opacity, float signed_scale) {
    const auto position = std::find(pipeline.fields.begin(), pipeline.fields.end(), field.image);
    if (position == pipeline.fields.end())
        throw std::invalid_argument("No volume view configured for the selected field");
    if (!width || !height || !std::isfinite(signed_scale) || signed_scale < 0 ||
        (signed_scale && !std::isfinite(1.0f / signed_scale)))
        throw std::invalid_argument("Invalid volume extent or scale");
    if (!std::isfinite(domain_box_opacity) || domain_box_opacity < 0 || domain_box_opacity > 1)
        throw std::invalid_argument("Domain box opacity must be between zero and one");
    if (!std::isfinite(camera.zoom) || camera.zoom < 0.5f || camera.zoom > 3.0f)
        throw std::invalid_argument("Camera zoom must be between 0.5 and 3");
    const auto& grid = field.domain;
    std::array<float, 4> origin_spacing{};
    std::array<float, 3> center{};
    float radius{};
    double radius_squared = 0;
    for (size_t axis = 0; axis < 3; ++axis) {
        origin_spacing[axis] = grid.origin[axis];
        const double half = 0.5 * grid.spacing * grid.dimensions[axis];
        center[axis] = static_cast<float>(grid.origin[axis] + half);
        radius_squared += half * half;
    }
    origin_spacing[3] = grid.spacing;
    radius = static_cast<float>(std::sqrt(radius_squared));
    if (!std::isfinite(radius) || radius <= 0)
        throw std::invalid_argument("Grid bounds cannot be represented for rendering");

    const float angle = camera.yaw;
    const float c = std::cos(angle), s = std::sin(angle);
    const float tilt = camera.pitch, ct = std::cos(tilt), st = std::sin(tilt);
    const float aspect = static_cast<float>(width) / height;
    const float tangent = std::tan(0.785398163f * 0.5f);
    const float half_fov = std::atan(tangent * std::fmin(aspect, 1.0f));
    const float distance = 1.1f * radius / (std::sin(half_fov) * camera.zoom);
    // Orbit basis, with rays expressed in grid space.
    const std::array<float, 3> right{c, 0, s};
    const std::array<float, 3> up{s * st, ct, -c * st};
    const std::array<float, 3> back{-s * ct, st, c * ct};
    const Transform transform{
        {center[0] + distance * back[0], center[1] + distance * back[1],
         center[2] + distance * back[2], signed_scale > 0 ? 1.0f / signed_scale : 0.0f},
        {right[0] * tangent * aspect, right[1] * tangent * aspect, right[2] * tangent * aspect, 0},
        {up[0] * tangent, up[1] * tangent, up[2] * tangent, 0},
        {-back[0], -back[1], -back[2], domain_box_opacity},
        {origin_spacing[0], origin_spacing[1], origin_spacing[2], origin_spacing[3]}};
    gpu::transition(gpu, *field.image, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    const D3D12_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
    const D3D12_RECT scissor{0, 0, LONG(width), LONG(height)};
    constexpr float clear[] = {0.055f, 0.065f, 0.085f, 1.0f};
    auto* command = gpu.list.Get();
    command->RSSetViewports(1, &viewport);
    command->RSSetScissorRects(1, &scissor);
    command->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    command->ClearRenderTargetView(rtv, clear, 0, nullptr);
    ID3D12DescriptorHeap* heaps[] = {pipeline.heap.Get()};
    command->SetDescriptorHeaps(1, heaps);
    command->SetGraphicsRootSignature(pipeline.root.Get());
    command->SetPipelineState(pipeline.pipeline.Get());
    command->SetGraphicsRoot32BitConstants(0, sizeof(Transform) / 4, &transform, 0);
    auto handle = pipeline.heap->GetGPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<UINT64>(position - pipeline.fields.begin()) * pipeline.descriptor_stride;
    command->SetGraphicsRootDescriptorTable(1, handle);
    command->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    command->DrawInstanced(3, 1, 0, 0);
}

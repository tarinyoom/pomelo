#include "graphics/gpu.hpp"

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>

void gpu::check(HRESULT result, const char* operation) {
    if (SUCCEEDED(result)) return;
    char code[16];
    std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(result));
    throw std::runtime_error(std::string(operation) + " failed (" + code + ")");
}

gpu::Device::Device(bool warp) {
    UINT flags = 0;
#ifdef _DEBUG
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
        debug->EnableDebugLayer();
        flags = DXGI_CREATE_FACTORY_DEBUG;
    }
#endif
    check(CreateDXGIFactory2(flags, IID_PPV_ARGS(&factory)), "Create DXGI factory");
    if (warp) {
        check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)), "Find WARP adapter");
        check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)), "Create WARP device");
    } else {
        for (UINT i = 0;; ++i) {
            const auto result = factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                IID_PPV_ARGS(&adapter));
            if (result == DXGI_ERROR_NOT_FOUND) break;
            check(result, "Enumerate adapters");
            DXGI_ADAPTER_DESC1 description{};
            check(adapter->GetDesc1(&description), "Describe adapter");
            if (!(description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
                SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) break;
        }
        if (!device) throw std::runtime_error("No Direct3D 12 hardware adapter was found");
    }
    D3D12_FEATURE_DATA_SHADER_MODEL shader_model{D3D_SHADER_MODEL_6_0};
    check(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shader_model, sizeof(shader_model)), "Check shader model");
    if (shader_model.HighestShaderModel < D3D_SHADER_MODEL_6_0)
        throw std::runtime_error("Pomelo requires Shader Model 6.0");
    if (flags) check(device.As(&debug_messages), "Get D3D12 debug message queue");

    const D3D12_COMMAND_QUEUE_DESC queue_description{D3D12_COMMAND_LIST_TYPE_DIRECT};
    check(device->CreateCommandQueue(&queue_description, IID_PPV_ARGS(&queue)), "Create direct queue");
    for (auto& slot : slots)
        check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.allocator)), "Create command allocator");
    check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slots[0].allocator.Get(), nullptr,
        IID_PPV_ARGS(&list)), "Create command list");
    check(list->Close(), "Close initial command list");
    check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "Create fence");
    event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) check(HRESULT_FROM_WIN32(GetLastError()), "Create fence event");
}

gpu::Device::~Device() {
    try { wait_idle(); } catch (...) {}
    if (event) CloseHandle(event);
}

void gpu::Device::wait(uint64_t value) {
    const auto completed = fence->GetCompletedValue();
    if (completed == UINT64_MAX) check(device->GetDeviceRemovedReason(), "Direct3D device removed");
    if (completed >= value) return;
    check(fence->SetEventOnCompletion(value, event), "Set fence event");
    if (WaitForSingleObject(event, INFINITE) != WAIT_OBJECT_0)
        throw std::runtime_error("Waiting for D3D12 fence failed");
    check(device->GetDeviceRemovedReason(), "Check device after fence wait");
}

void gpu::Device::wait_idle() {
    // Also order operations outside the command list, such as Present.
    check(queue->Signal(fence.Get(), ++last_signal), "Signal idle fence");
    wait(last_signal);
}

void gpu::Device::begin(uint32_t slot_index) {
    auto& slot = slots.at(slot_index);
    wait(slot.fence_value);
    slot.uploads.clear();
    check(slot.allocator->Reset(), "Reset command allocator");
    check(list->Reset(slot.allocator.Get(), nullptr), "Reset command list");
    current_slot = slot_index;
}

void gpu::Device::submit() {
    check(list->Close(), "Close command list");
    ID3D12CommandList* lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    check(queue->Signal(fence.Get(), ++last_signal), "Signal submission fence");
    slots[current_slot].fence_value = last_signal;
}

void gpu::Device::check_debug_messages() {
    if (!debug_messages) return;
    bool errors = false;
    for (UINT64 i = 0; i < debug_messages->GetNumStoredMessages(); ++i) {
        SIZE_T bytes = 0;
        check(debug_messages->GetMessage(i, nullptr, &bytes), "Get debug message size");
        std::vector<unsigned char> storage(bytes);
        auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
        check(debug_messages->GetMessage(i, message, &bytes), "Get debug message");
        if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) {
            errors = true;
            std::fprintf(stderr, "D3D12: %s\n", message->pDescription);
        }
    }
    debug_messages->ClearStoredMessages();
    if (errors) throw std::runtime_error("D3D12 debug layer reported errors");
}

namespace {
gpu::Image allocate(gpu::Device& gpu, const D3D12_RESOURCE_DESC& description,
                    D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    heap.CreationNodeMask = heap.VisibleNodeMask = 1;
    gpu::Image image;
    image.state = state;
    image.format = description.Format;
    gpu::check(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
        state, nullptr, IID_PPV_ARGS(&image.resource)), "Allocate resource");
    return image;
}
struct Footprint {
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT rows{};
    UINT64 bytes{};
};
Footprint footprint(gpu::Device& gpu, const gpu::Image& image) {
    const auto description = image.resource->GetDesc();
    Footprint result;
    gpu.device->GetCopyableFootprints(&description, 0, 1, 0, &result.layout, &result.rows, nullptr, &result.bytes);
    return result;
}
D3D12_TEXTURE_COPY_LOCATION subresource(const gpu::Image& image) {
    D3D12_TEXTURE_COPY_LOCATION copy{};
    copy.pResource = image.resource.Get();
    copy.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    copy.SubresourceIndex = 0;
    return copy;
}
D3D12_TEXTURE_COPY_LOCATION placed(const gpu::Image& buffer, const Footprint& f) {
    D3D12_TEXTURE_COPY_LOCATION copy{};
    copy.pResource = buffer.resource.Get();
    copy.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    copy.PlacedFootprint = f.layout;
    return copy;
}
}

gpu::Image gpu::texture(Device& gpu, uint32_t width, uint32_t height, uint32_t depth,
                        DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC description{};
    description.Dimension = depth ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    description.Width = width;
    description.Height = height;
    if (depth > D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION) throw std::invalid_argument("Texture depth exceeds D3D12 limits");
    description.DepthOrArraySize = static_cast<UINT16>(depth ? depth : 1);
    description.MipLevels = 1;
    description.Format = format;
    description.SampleDesc.Count = 1;
    description.Flags = flags;
    return allocate(gpu, description, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
}

gpu::Image gpu::buffer(Device& gpu, uint64_t bytes, D3D12_HEAP_TYPE type,
                       D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    description.Width = bytes;
    description.Height = 1;
    description.DepthOrArraySize = description.MipLevels = 1;
    description.SampleDesc.Count = 1;
    description.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    description.Flags = flags;
    return allocate(gpu, description, type, state);
}

void gpu::transition(Device& gpu, Image& image, D3D12_RESOURCE_STATES state) {
    if (image.state == state) return;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {image.resource.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, image.state, state};
    gpu.list->ResourceBarrier(1, &barrier);
    image.state = state;
}

void gpu::uav_barrier(Device& gpu, const Image& image) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = image.resource.Get();
    gpu.list->ResourceBarrier(1, &barrier);
}

void gpu::upload_texture(Device& gpu, Image& image, const void* data, uint32_t bytes_per_texel) {
    const auto f = footprint(gpu, image);
    auto upload = buffer(gpu, f.bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped{};
    constexpr D3D12_RANGE no_read{0, 0};
    check(upload.resource->Map(0, &no_read, &mapped), "Map texture upload");
    const auto row_bytes = size_t(f.layout.Footprint.Width) * bytes_per_texel;
    const auto pitch = f.layout.Footprint.RowPitch;
    const auto total_rows = size_t(f.rows) * f.layout.Footprint.Depth;
    for (size_t y = 0; y < total_rows; ++y)
        std::memcpy(static_cast<unsigned char*>(mapped) + f.layout.Offset + y * pitch,
            static_cast<const unsigned char*>(data) + y * row_bytes, row_bytes);
    upload.resource->Unmap(0, nullptr);
    transition(gpu, image, D3D12_RESOURCE_STATE_COPY_DEST);
    const auto source = placed(upload, f);
    const auto destination = subresource(image);
    gpu.list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    gpu.slots[gpu.current_slot].uploads.push_back(std::move(upload.resource));
}

void gpu::upload_buffer(Device& gpu, Image& image, const void* data, uint64_t bytes) {
    auto upload = buffer(gpu, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    constexpr D3D12_RANGE no_read{0, 0};
    void* mapped{};
    check(upload.resource->Map(0, &no_read, &mapped), "Map buffer upload");
    std::memcpy(mapped, data, size_t(bytes));
    upload.resource->Unmap(0, nullptr);
    transition(gpu, image, D3D12_RESOURCE_STATE_COPY_DEST);
    gpu.list->CopyBufferRegion(image.resource.Get(), 0, upload.resource.Get(), 0, bytes);
    gpu.slots[gpu.current_slot].uploads.push_back(std::move(upload.resource));
}

std::vector<unsigned char> gpu::read_texture(Device& gpu, Image& image, uint32_t bytes_per_texel) {
    const auto f = footprint(gpu, image);
    const auto row_bytes = size_t(f.layout.Footprint.Width) * bytes_per_texel;
    const auto pitch = f.layout.Footprint.RowPitch;
    const auto total_rows = size_t(f.rows) * f.layout.Footprint.Depth;
    std::vector<unsigned char> result(row_bytes * total_rows);
    auto readback = buffer(gpu, f.bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    gpu.begin(0);
    transition(gpu, image, D3D12_RESOURCE_STATE_COPY_SOURCE);
    const auto source = subresource(image);
    const auto destination = placed(readback, f);
    gpu.list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    gpu.submit();
    gpu.wait(gpu.last_signal);
    void* mapped{};
    const D3D12_RANGE read{0, size_t(f.bytes)};
    check(readback.resource->Map(0, &read, &mapped), "Map texture readback");
    for (size_t y = 0; y < total_rows; ++y)
        std::memcpy(result.data() + y * row_bytes,
            static_cast<const unsigned char*>(mapped) + f.layout.Offset + y * pitch, row_bytes);
    constexpr D3D12_RANGE no_write{0, 0};
    readback.resource->Unmap(0, &no_write);
    return result;
}

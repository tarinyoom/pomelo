#pragma once

#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <vector>

namespace gpu {
using Microsoft::WRL::ComPtr;
inline constexpr uint32_t frame_slots = 2;

struct Image {
    ComPtr<ID3D12Resource> resource;
    D3D12_RESOURCE_STATES state{D3D12_RESOURCE_STATE_COMMON};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
};

struct Device {
    ComPtr<IDXGIFactory6> factory;
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12InfoQueue> debug_messages;
    struct Slot {
        ComPtr<ID3D12CommandAllocator> allocator;
        std::vector<ComPtr<ID3D12Resource>> uploads;
        uint64_t fence_value{};
    };
    std::array<Slot, frame_slots> slots;
    uint32_t current_slot{};
    uint64_t last_signal{};
    HANDLE event{};

    explicit Device(bool warp = false);
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    void wait(uint64_t);
    void wait_idle();
    void begin(uint32_t slot);
    void submit();
    // Drain the debug queue and fail validation on D3D12 errors.
    void check_debug_messages();
};

void check(HRESULT, const char* operation);
Image texture(Device&, uint32_t width, uint32_t height, uint32_t depth,
              DXGI_FORMAT, D3D12_RESOURCE_FLAGS);
Image buffer(Device&, uint64_t bytes, D3D12_HEAP_TYPE, D3D12_RESOURCE_STATES,
             D3D12_RESOURCE_FLAGS = D3D12_RESOURCE_FLAG_NONE);
void transition(Device&, Image&, D3D12_RESOURCE_STATES);
void uav_barrier(Device&, const Image&);
void upload_texture(Device&, Image&, const void* tightly_packed, uint32_t bytes_per_texel);
void upload_buffer(Device&, Image&, const void*, uint64_t bytes);
// These synchronous readbacks are only for the offscreen validation tool.
std::vector<unsigned char> read_texture(Device&, Image&, uint32_t bytes_per_texel);
}

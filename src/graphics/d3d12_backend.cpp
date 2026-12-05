#include "graphics/d3d12_backend.hpp"
#include "graphics/solver.hpp"
#include "graphics/volume_view.hpp"

#include "imgui.h"
#include "backends/imgui_impl_dx12.h"

#include <cstdio>
#include <stdexcept>
#include <string>

namespace {
constexpr UINT back_buffer_count = 2;
struct GuiRenderer {
    gpu::ComPtr<ID3D12DescriptorHeap> heap;
    std::array<bool, 16> used{};
    UINT stride{};
    bool initialized{};

    void create(gpu::Device& gpu) {
        if (!ImGui::GetCurrentContext()) return;
        const D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
            static_cast<UINT>(used.size()), D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
        gpu::check(gpu.device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)), "Create ImGui descriptor heap");
        stride = gpu.device->GetDescriptorHandleIncrementSize(desc.Type);
        ImGui_ImplDX12_InitInfo info;
        info.Device = gpu.device.Get();
        info.CommandQueue = gpu.queue.Get();
        info.NumFramesInFlight = gpu::frame_slots;
        info.RTVFormat = graphics::volume_format;
        info.UserData = this;
        info.SrvDescriptorHeap = heap.Get();
        info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* info,
                D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
            auto& self = *static_cast<GuiRenderer*>(info->UserData);
            for (size_t i = 0; i < self.used.size(); ++i) {
                if (self.used[i]) continue;
                self.used[i] = true;
                *cpu = self.heap->GetCPUDescriptorHandleForHeapStart();
                *gpu = self.heap->GetGPUDescriptorHandleForHeapStart();
                cpu->ptr += i * self.stride;
                gpu->ptr += i * self.stride;
                return;
            }
            throw std::runtime_error("ImGui descriptor heap exhausted");
        };
        info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo* info,
                D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
            auto& self = *static_cast<GuiRenderer*>(info->UserData);
            const auto base = self.heap->GetCPUDescriptorHandleForHeapStart();
            self.used[(cpu.ptr - base.ptr) / self.stride] = false;
        };
        if (!ImGui_ImplDX12_Init(&info)) throw std::runtime_error("Initialize Dear ImGui D3D12 backend");
        initialized = true;
    }
    ~GuiRenderer() {
        if (initialized) ImGui_ImplDX12_Shutdown();
    }
};
}

struct graphics::D3D12Backend::Impl {
    gpu::Device gpu;
    HWND window;
    gpu::ComPtr<IDXGISwapChain3> swapchain;
    gpu::ComPtr<ID3D12DescriptorHeap> rtv_heap;
    std::array<gpu::Image, back_buffer_count> back_buffers;
    UINT rtv_stride{};
    UINT width{}, height{}, slot{};
    simulation::Solver solver;
    VolumePipeline pipeline;
    GuiRenderer gui;
    std::array<bool, gpu::frame_slots> pressure_submitted{};
    std::string pressure_status{"Ready"};
    bool step_recorded{};
    bool occluded{};

    explicit Impl(HWND hwnd) : window(hwnd) {}
    ~Impl() {
        // All resources and both ImGui backends still exist during this wait.
        try { gpu.wait_idle(); } catch (...) {}
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rtv(UINT image) const {
        auto handle = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += SIZE_T(image) * rtv_stride;
        return handle;
    }
    void resize(UINT new_width, UINT new_height) {
        if (swapchain) {
            gpu.wait_idle();
            for (auto& image : back_buffers) image = {};
            gpu::check(swapchain->ResizeBuffers(back_buffer_count, new_width, new_height, volume_format, 0),
                "Resize swapchain");
        } else {
            DXGI_SWAP_CHAIN_DESC1 info{};
            info.Width = new_width;
            info.Height = new_height;
            info.Format = volume_format;
            info.SampleDesc.Count = 1;
            info.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            info.BufferCount = back_buffer_count;
            info.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            gpu::ComPtr<IDXGISwapChain1> initial;
            gpu::check(gpu.factory->CreateSwapChainForHwnd(gpu.queue.Get(), window, &info, nullptr, nullptr, &initial),
                "Create HWND swapchain");
            gpu::check(initial.As(&swapchain), "Get DXGI swapchain");
            gpu::check(gpu.factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER), "Disable DXGI Alt+Enter");
            const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, back_buffer_count};
            gpu::check(gpu.device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&rtv_heap)), "Create swapchain RTV heap");
            rtv_stride = gpu.device->GetDescriptorHandleIncrementSize(heap.Type);
        }
        for (UINT i = 0; i < back_buffer_count; ++i) {
            auto& buffer = back_buffers[i];
            gpu::check(swapchain->GetBuffer(i, IID_PPV_ARGS(&buffer.resource)), "Get swapchain buffer");
            buffer.state = D3D12_RESOURCE_STATE_PRESENT;
            buffer.format = volume_format;
            gpu.device->CreateRenderTargetView(buffer.resource.Get(), nullptr, rtv(i));
        }
        width = new_width;
        height = new_height;
    }
};

graphics::D3D12Backend::D3D12Backend(void* native_window, const simulation::InitialConditions& initial,
    const simulation::SmokeParameters& smoke, std::span<const std::array<float, 3>> sources,
    uint32_t pressure_iterations) : impl_(std::make_unique<Impl>(static_cast<HWND>(native_window))) {
    auto& i = *impl_;
    i.gpu.begin(0);
    simulation::create_solver(i.solver, i.gpu, initial, smoke, sources, pressure_iterations, gpu::frame_slots);
    const std::array fields{&i.solver.density[0], &i.solver.density[1], &i.solver.pressure[0], &i.solver.pressure[1]};
    create_volume_pipeline(i.pipeline, i.gpu, fields);
    i.gpu.submit();
    i.gpu.wait_idle();
    i.gpu.check_debug_messages();
    i.gui.create(i.gpu);
}

graphics::D3D12Backend::~D3D12Backend() = default;

graphics::Frame graphics::D3D12Backend::begin_frame() {
    auto& i = *impl_;
    RECT rect{};
    if (!GetClientRect(i.window, &rect))
        gpu::check(HRESULT_FROM_WIN32(GetLastError()), "Get window client rectangle");
    if (rect.right <= 0 || rect.bottom <= 0) return {};
    const auto width = static_cast<UINT>(rect.right), height = static_cast<UINT>(rect.bottom);
    if (width != i.width || height != i.height) i.resize(width, height);
    if (i.occluded) {
        const auto result = i.swapchain->Present(0, DXGI_PRESENT_TEST);
        if (result == DXGI_STATUS_OCCLUDED) {
            Sleep(10);
            return {};
        }
        gpu::check(result, "Test swapchain visibility");
        i.occluded = false;
    }
    i.gpu.begin(i.slot);
    if (i.pressure_submitted[i.slot]) {
        const auto diagnostics = simulation::read_pressure_diagnostics(i.solver, i.slot);
        if (!diagnostics.finite) i.pressure_status = "Pressure solve produced nonfinite values";
        else if (!simulation::pressure_converged(diagnostics))
            i.pressure_status = "Pressure iteration budget exhausted: residual " + std::to_string(diagnostics.residual_rms)
                + ", RHS RMS " + std::to_string(diagnostics.rhs_rms);
        else i.pressure_status = "Ready";
        i.pressure_submitted[i.slot] = false;
    }
    i.gpu.check_debug_messages();
    const auto image = i.swapchain->GetCurrentBackBufferIndex();
    gpu::transition(i.gpu, i.back_buffers[image], D3D12_RESOURCE_STATE_RENDER_TARGET);
    i.step_recorded = false;
    return {i.gpu.list.Get(), image, i.slot, true};
}

void graphics::D3D12Backend::begin_gui_frame() {
    if (impl_->gui.initialized) ImGui_ImplDX12_NewFrame();
}

graphics::SimulationOutput graphics::D3D12Backend::step_simulation(Frame frame) {
    auto& i = *impl_;
    if (i.step_recorded) throw std::logic_error("Simulation already recorded for this frame");
    simulation::step_solver(i.solver, i.gpu, frame.frame_index);
    i.step_recorded = true;
    auto& s = i.solver;
    return {{&s.density[s.current], s.domain, s.submitted_steps},
            {&s.pressure[s.pressure_current], s.domain, s.submitted_steps}};
}

void graphics::D3D12Backend::render_volume(Frame frame, const FieldView& field,
    const OrbitCamera& camera, float domain_box_opacity) {
    auto& i = *impl_;
    const bool pressure = field.image == &i.solver.pressure[0] || field.image == &i.solver.pressure[1];
    record_volume_view(i.pipeline, i.gpu, field, i.rtv(frame.image_index), i.width, i.height,
        camera, domain_box_opacity, pressure ? 0.25f : 0.0f);
}

void graphics::D3D12Backend::end_frame(Frame frame) {
    auto& i = *impl_;
    if (i.gui.initialized) {
        ID3D12DescriptorHeap* heaps[] = {i.gui.heap.Get()};
        i.gpu.list->SetDescriptorHeaps(1, heaps);
        ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), i.gpu.list.Get());
    }
    gpu::transition(i.gpu, i.back_buffers[frame.image_index], D3D12_RESOURCE_STATE_PRESENT);
    i.gpu.submit();
    const auto result = i.swapchain->Present(1, 0);
    gpu::check(result, "Present swapchain");
    i.occluded = result == DXGI_STATUS_OCCLUDED;
    i.pressure_submitted[frame.frame_index] = i.step_recorded;
    i.slot = (i.slot + 1) % gpu::frame_slots;
}
void graphics::D3D12Backend::wait_idle() {
    impl_->gpu.wait_idle();
    impl_->gpu.check_debug_messages();
}
std::string_view graphics::D3D12Backend::simulation_status() const { return impl_->pressure_status; }

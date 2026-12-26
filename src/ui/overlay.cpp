#include "overlay.h"
#include "model.h"
#include "font.h"
#include "imgui.h"
#include "backends/imgui_impl_dx12.h"
#include <commctrl.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

namespace abf::ui {
namespace {
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

struct ScopedContext {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    explicit ScopedContext(ImGuiContext* current) { ImGui::SetCurrentContext(current); }
    ~ScopedContext() { ImGui::SetCurrentContext(previous); }
};

// Use only messages already delivered to this game's HWND. There is no global
// keyboard polling, registration of raw input, capture, focus or cursor change.
enum class Kind { Point, Button, Wheel, Key, Digit, Focus };
struct Event { Kind kind; int x = 0, y = 0; };

ImGuiKey navKey(WPARAM key) {
    switch (key) {
    case VK_F1: return ImGuiKey_F1;
    case VK_F3: return ImGuiKey_F3;
    case VK_ESCAPE: return ImGuiKey_Escape;
    case VK_TAB: return ImGuiKey_Tab;
    case VK_SHIFT: return ImGuiKey(ImGuiMod_Shift);
    case VK_LEFT: return ImGuiKey_LeftArrow;
    case VK_RIGHT: return ImGuiKey_RightArrow;
    case VK_UP: return ImGuiKey_UpArrow;
    case VK_DOWN: return ImGuiKey_DownArrow;
    case VK_PRIOR: return ImGuiKey_PageUp;
    case VK_NEXT: return ImGuiKey_PageDown;
    case VK_HOME: return ImGuiKey_Home;
    case VK_END: return ImGuiKey_End;
    case VK_DELETE: return ImGuiKey_Delete;
    case VK_BACK: return ImGuiKey_Backspace;
    case VK_SPACE: return ImGuiKey_Space;
    case VK_RETURN: return ImGuiKey_Enter;
    default: return ImGuiKey_None;
    }
}

class WindowInput {
    std::mutex lock_;
    std::array<Event, 512> events_{};
    size_t count_ = 0;
    std::array<bool, 256> ownedKeys_{};
    std::array<bool, 5> ownedButtons_{};
    bool enabled_ = false, clear_ = true, relative_ = false;
    int x_ = 0, y_ = 0;
    uint64_t generation_ = 0;

    void push(Event event) {
        if (event.kind == Kind::Point && count_ && events_[count_-1].kind == Kind::Point) {
            events_[count_-1] = event;
            return;
        }
        if (count_ == events_.size()) {
            count_ = 0;
            clear_ = true;
        }
        events_[count_++] = event;
    }

    void change(bool show) {
        if (enabled_ == show) return;
        enabled_ = show;
        ++generation_;
        count_ = 0;
        clear_ = true;
        relative_ = false;
        x_ = y_ = -1;
    }

    bool button(int index, bool down) {
        if (!down && !ownedButtons_[index]) return false;
        if (down && !enabled_) return false;
        ownedButtons_[index] = down;
        if (enabled_) push({Kind::Button, index, down});
        return true;
    }

public:
    void set(bool show) {
        std::lock_guard guard(lock_);
        change(show);
    }
    void close(uint64_t generation) {
        std::lock_guard guard(lock_);
        if (generation_ == generation) change(false);
    }
    bool visible(uint64_t& generation) {
        std::lock_guard guard(lock_);
        generation = generation_;
        return enabled_;
    }

    // Called from the window owner thread. Never invokes ImGui or D3D.
    bool consume(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
        std::lock_guard guard(lock_);
        if (msg == WM_KILLFOCUS || msg == WM_CANCELMODE) {
            ownedKeys_.fill(false);
            ownedButtons_.fill(false);
            relative_ = false;
            count_ = 0;
            clear_ = true;
            if (enabled_) push({Kind::Focus, 0});
            return false;
        }
        if (msg == WM_SETFOCUS && enabled_) {
            push({Kind::Focus, 1});
            return false;
        }
        if (msg == WM_KEYDOWN || msg == WM_KEYUP) {
            if (w >= ownedKeys_.size()) return false;
            const bool down = msg == WM_KEYDOWN;
            const bool repeat = (l & (LPARAM(1) << 30)) != 0;
            if (!down && !ownedKeys_[w]) return false;
            if (down && repeat && !ownedKeys_[w]) return false;
            if (w == VK_F8) {
                if (down && !repeat) change(!enabled_);
                ownedKeys_[w] = down;
                return true;
            }
            if (!enabled_ && !ownedKeys_[w]) return false;
            ownedKeys_[w] = down;
            const auto key = navKey(w);
            if (enabled_ && key != ImGuiKey_None) push({Kind::Key, int(key), down});
            return true;
        }
        if (msg == WM_CHAR && enabled_) {
            if (w >= '0' && w <= '9') push({Kind::Digit, static_cast<int>(w)});
            return true;
        }
        if (msg >= WM_LBUTTONDOWN && msg <= WM_XBUTTONDBLCLK) {
            int index = -1;
            switch (msg) {
            case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP: index = 0; break;
            case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: case WM_RBUTTONUP: index = 1; break;
            case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_MBUTTONUP: index = 2; break;
            case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: case WM_XBUTTONUP:
                index = GET_XBUTTON_WPARAM(w) == XBUTTON1 ? 3 : 4;
                break;
            default: break;
            }
            if (index != -1) {
                if (enabled_ && !relative_) push({Kind::Point, GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                return button(index, msg != WM_LBUTTONUP && msg != WM_RBUTTONUP &&
                                      msg != WM_MBUTTONUP && msg != WM_XBUTTONUP);
            }
        }
        if (!enabled_) return false;
        if (msg == WM_MOUSEMOVE) {
            if (GetCapture() != hwnd) relative_ = false;
            if (!relative_) {
                x_ = GET_X_LPARAM(l);
                y_ = GET_Y_LPARAM(l);
                push({Kind::Point, x_, y_});
            }
            return true;
        }
        if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
            push({Kind::Wheel, msg == WM_MOUSEHWHEEL, GET_WHEEL_DELTA_WPARAM(w)});
            return true;
        }
        if (msg == WM_INPUT && GET_RAWINPUT_CODE_WPARAM(w) == RIM_INPUT) {
            RAWINPUT raw{};
            UINT size = sizeof(raw);
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, &raw, &size,
                                sizeof(RAWINPUTHEADER)) == UINT(-1) || raw.header.dwType != RIM_TYPEMOUSE)
                return false;
            const auto& mouse = raw.data.mouse;
            // In mouselook mode the game may lock the system cursor at screen
            // center. Move only the software pointer within this game's client.
            RECT r{};
            if (GetCapture() == hwnd && !(mouse.usFlags & MOUSE_MOVE_ABSOLUTE) &&
                GetClientRect(hwnd, &r) && r.right > 0 && r.bottom > 0) {
                relative_ = true;
                if (x_ < 0 || y_ < 0) {
                    x_ = r.right / 2;
                    y_ = r.bottom / 2;
                }
                x_ = static_cast<int>(std::clamp<int64_t>(int64_t(x_) + mouse.lLastX, 0, r.right - 1));
                y_ = static_cast<int>(std::clamp<int64_t>(int64_t(y_) + mouse.lLastY, 0, r.bottom - 1));
                push({Kind::Point, x_, y_});
            }
            return true;
        }
        return false;
    }

    // Called only under the render lock, after selecting our ImGui context.
    void feed(ImGuiIO& io, float sx, float sy) {
        std::lock_guard guard(lock_);
        if (clear_) {
            io.ClearEventsQueue();
            io.ClearInputKeys();
            io.ClearInputMouse();
            io.AddFocusEvent(true);
            clear_ = false;
        }
        io.MouseDrawCursor = relative_;
        for (size_t i = 0; i < count_; ++i) {
            const auto& e = events_[i];
            switch (e.kind) {
            case Kind::Point: io.AddMousePosEvent(e.x * sx, e.y * sy); break;
            case Kind::Button: io.AddMouseButtonEvent(e.x, e.y != 0); break;
            case Kind::Wheel:
                io.AddMouseWheelEvent(e.x ? -e.y / float(WHEEL_DELTA) : 0.f,
                                      e.x ? 0.f : e.y / float(WHEEL_DELTA));
                break;
            case Kind::Key: io.AddKeyEvent(ImGuiKey(e.x), e.y != 0); break;
            case Kind::Digit: io.AddInputCharacter(static_cast<unsigned>(e.x)); break;
            case Kind::Focus: io.AddFocusEvent(e.x != 0); break;
            }
        }
        count_ = 0;
    }
};

struct Binding { std::weak_ptr<WindowInput> input; };

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR key, DWORD_PTR data) {
    auto* binding = reinterpret_cast<Binding*>(data);
    auto input = binding->input.lock();
    if (msg == WM_NCDESTROY || !input) {
        if (RemoveWindowSubclass(hwnd, windowProc, key)) delete binding;
        if (input) input->set(false);
    } else if (input->consume(hwnd, msg, w, l)) {
        if (msg == WM_INPUT) return DefWindowProcW(hwnd, msg, w, l);
        if (msg >= WM_XBUTTONDOWN && msg <= WM_XBUTTONDBLCLK) return TRUE;
        return 0;
    }
    return DefSubclassProc(hwnd, msg, w, l);
}

struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    UINT64 submitted = 0;
};

bool sameDevice(ID3D12Device* device, ID3D12CommandQueue* queue, IDXGISwapChain3* chain) {
    ComPtr<ID3D12Device> q, sc;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&q))) || FAILED(chain->GetDevice(IID_PPV_ARGS(&sc)))) return false;
    const auto id = device->GetAdapterLuid();
    const auto qid = q->GetAdapterLuid(), sid = sc->GetAdapterLuid();
    return id.LowPart == qid.LowPart && id.HighPart == qid.HighPart &&
           id.LowPart == sid.LowPart && id.HighPart == sid.HighPart;
}

} // namespace

struct Overlay::Impl {
    std::mutex render;
    std::shared_ptr<WindowInput> input = std::make_shared<WindowInput>();
    HWND hwnd{};
    ImGuiContext* ctx = nullptr;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<IDXGISwapChain3> chain;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12DescriptorHeap> rtv, srv;
    std::vector<Slot> slots;
    std::vector<ComPtr<ID3D12Resource>> buffers;
    UINT64 submitted = 0;
    UINT stride = 0;
    size_t next = 0;
    bool backend = false, ended = false;
    Clock::time_point last{};
    UINT_PTR key() const { return reinterpret_cast<UINT_PTR>(this); }

    bool attach() {
        auto binding = std::make_unique<Binding>();
        binding->input = input;
        if (!SetWindowSubclass(hwnd, windowProc, key(), reinterpret_cast<DWORD_PTR>(binding.get()))) return false;
        binding.release();
        return true;
    }

    void detach() {
        DWORD_PTR data = 0;
        if (GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId() &&
            GetWindowSubclass(hwnd, windowProc, key(), &data) &&
            RemoveWindowSubclass(hwnd, windowProc, key()))
            delete reinterpret_cast<Binding*>(data);
    }

    bool createHeap(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count,
                    D3D12_DESCRIPTOR_HEAP_FLAGS flags, ComPtr<ID3D12DescriptorHeap>& heap) {
        D3D12_DESCRIPTOR_HEAP_DESC d{};
        d.Type = type;
        d.NumDescriptors = count;
        d.Flags = flags;
        return SUCCEEDED(device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&heap)));
    }

    D3D12_CPU_DESCRIPTOR_HANDLE target(UINT i) const {
        auto handle = rtv->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += static_cast<SIZE_T>(i) * stride;
        return handle;
    }

    bool createTargets() {
        DXGI_SWAP_CHAIN_DESC1 d{};
        if (FAILED(chain->GetDesc1(&d)) || !d.BufferCount || d.BufferCount > DXGI_MAX_SWAP_CHAIN_BUFFERS ||
            d.SampleDesc.Count != 1 || !(d.BufferUsage & DXGI_USAGE_RENDER_TARGET_OUTPUT)) return false;
        if (!createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, d.BufferCount, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, rtv) ||
            !createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, srv))
            return false;
        stride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        slots.resize(d.BufferCount);
        buffers.resize(d.BufferCount);
        for (UINT i = 0; i < d.BufferCount; ++i) {
            auto& slot = slots[i];
            if (FAILED(chain->GetBuffer(i, IID_PPV_ARGS(&buffers[i]))) ||
                FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.allocator))) ||
                FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slot.allocator.Get(), nullptr,
                                                 IID_PPV_ARGS(&slot.list))) || FAILED(slot.list->Close()))
                return false;
            device->CreateRenderTargetView(buffers[i].Get(), nullptr, target(i));
        }
        next = 0;
        ImGui_ImplDX12_InitInfo info{};
        info.Device = device.Get();
        info.CommandQueue = queue.Get();
        info.NumFramesInFlight = static_cast<int>(slots.size());
        info.RTVFormat = buffers[0]->GetDesc().Format;
        info.SrvDescriptorHeap = srv.Get();
        info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* i, D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
                                       D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
            *cpu = i->SrvDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
            *gpu = i->SrvDescriptorHeap->GetGPUDescriptorHandleForHeapStart();
        };
        info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE,
                                     D3D12_GPU_DESCRIPTOR_HANDLE) {};
        backend = ImGui_ImplDX12_Init(&info);
        return backend && ImGui_ImplDX12_CreateDeviceObjects();
    }

    void retire() {
        // Only wait for our own work, and only while resizing or shutting down.
        if (submitted && fence && fence->GetCompletedValue() < submitted) {
            HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            const bool signal = ready && SUCCEEDED(fence->SetEventOnCompletion(submitted, ready));
            while (fence->GetCompletedValue() < submitted && SUCCEEDED(device->GetDeviceRemovedReason())) {
                if (signal) WaitForSingleObject(ready, 100);
                else Sleep(1);
            }
            if (ready) CloseHandle(ready);
        }
        if (backend) ImGui_ImplDX12_Shutdown();
        backend = false;
        slots.clear();
        buffers.clear();
        rtv.Reset();
        srv.Reset();
    }

    bool submit(ImDrawData* data, UINT index) {
        auto& slot = slots[next];
        if (FAILED(slot.allocator->Reset()) || FAILED(slot.list->Reset(slot.allocator.Get(), nullptr)))
            return false;
        auto* cmd = slot.list.Get();
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = buffers[index].Get();
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &barrier);
        const auto view = target(index);
        cmd->OMSetRenderTargets(1, &view, FALSE, nullptr);
        ID3D12DescriptorHeap* heaps[] = {srv.Get()};
        cmd->SetDescriptorHeaps(1, heaps);
        ImGui_ImplDX12_RenderDrawData(data, cmd);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        cmd->ResourceBarrier(1, &barrier);
        if (FAILED(cmd->Close())) return false;
        ID3D12CommandList* lists[] = {cmd};
        queue->ExecuteCommandLists(1, lists);
        if (FAILED(queue->Signal(fence.Get(), submitted + 1))) return false;
        slot.submitted = ++submitted;
        // ImGui rotates upload buffers in draw order, independent of DXGI's current index.
        next = (next + 1) % slots.size();
        return true;
    }
};

Overlay::~Overlay() { shutdown(); }

bool Overlay::init(HWND hwnd, ID3D12Device* device, ID3D12CommandQueue* queue, IDXGISwapChain3* chain) {
    if (!hwnd || !device || !queue || !chain || std::atomic_load(&impl_) ||
        GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId() ||
        queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT || !sameDevice(device, queue, chain))
        return false;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    if (FAILED(chain->GetDesc1(&desc))) return false;
    auto p = std::make_shared<Impl>();
    p->hwnd = hwnd;
    p->device = device;
    p->queue = queue;
    p->chain = chain;
    if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&p->fence)))) return false;
    ScopedContext current(nullptr);
    IMGUI_CHECKVERSION();
    p->ctx = ImGui::CreateContext();
    if (!p->ctx) return false;
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
    io.ConfigNavMoveSetMousePos = false;
    auto& platform = ImGui::GetPlatformIO();
    platform.Platform_SetClipboardTextFn = nullptr;
    platform.Platform_GetClipboardTextFn = nullptr;
    platform.Platform_SetImeDataFn = nullptr;
    if (!detail::loadFont(*io.Fonts, detail::fontPixels(desc.Height)) || !p->attach()) {
        ImGui::DestroyContext(p->ctx);
        return false;
    }
    std::atomic_store(&impl_, p);
    return true;
}

void Overlay::setVisible(bool enabled) {
    if (auto p = std::atomic_load(&impl_)) p->input->set(enabled);
}

bool Overlay::draw(nv::Settings& desired, const nv::Capabilities& caps, const nv::Status& status,
                   float fps, RenderInfo render) {
    auto p = std::atomic_load(&impl_);
    uint64_t generation = 0;
    if (!p || !p->input->visible(generation)) return false;
    std::lock_guard guard(p->render);
    if (p->ended || !p->ctx || IsIconic(p->hwnd)) return false;
    ScopedContext current(p->ctx);
    if (!p->backend && !p->createTargets()) {
        p->retire();
        p->input->close(generation);
        return false;
    }
    const UINT index = p->chain->GetCurrentBackBufferIndex();
    if (index >= p->buffers.size()) return false;
    const auto done = p->fence->GetCompletedValue();
    if (done == UINT64_MAX) {
        p->input->close(generation);
        return false;
    }
    if (done < p->slots[p->next].submitted) return false;
    RECT client{};
    if (!GetClientRect(p->hwnd, &client) || client.right <= 0 || client.bottom <= 0) return false;
    const auto size = p->buffers[index]->GetDesc();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {static_cast<float>(size.Width), static_cast<float>(size.Height)};
    io.FontGlobalScale = detail::fontPixels(size.Height) / io.Fonts->Fonts.front()->FontSize;
    auto now = Clock::now();
    io.DeltaTime = std::clamp(std::chrono::duration<float>(now - p->last).count(), 0.0001f, 0.1f);
    p->last = now;
    p->input->feed(io, io.DisplaySize.x / client.right, io.DisplaySize.y / client.bottom);
    ImGui_ImplDX12_NewFrame();
    ImGui::NewFrame();
    bool visible = true;
    const auto previous = desired;
    const detail::MenuFrame frame{std::chrono::duration<double>(now.time_since_epoch()).count(),
                                  generation, GetForegroundWindow() == p->hwnd};
    if (!render.outputWidth || !render.outputHeight) {
        render.outputWidth = static_cast<uint32_t>(size.Width);
        render.outputHeight = size.Height;
    }
    const bool changed = detail::drawMenu(desired, caps, status, fps, visible, frame, render);
    ImGui::Render();
    if (!visible) p->input->close(generation);
    ImDrawData* data = ImGui::GetDrawData();
    if (data && data->TotalVtxCount && !p->submit(data, index)) {
        desired = previous;
        p->input->close(generation);
        p->retire();
        return false;
    }
    return changed;
}

void Overlay::beforeResize() {
    if (auto p = std::atomic_load(&impl_)) {
        std::lock_guard guard(p->render);
        if (p->ended) return;
        ScopedContext current(p->ctx);
        p->retire();
    }
}

void Overlay::shutdown() {
    if (auto p = std::atomic_exchange(&impl_, std::shared_ptr<Impl>{})) {
        p->input->set(false);
        p->detach();
        std::lock_guard guard(p->render);
        p->ended = true;
        ScopedContext current(p->ctx);
        p->retire();
        ImGui::DestroyContext(p->ctx);
        p->ctx = nullptr;
    }
}
} // namespace abf::ui

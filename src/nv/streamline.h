#pragma once

// Public adapter API. Only the implementation needs the NVIDIA SDK include path.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstdint>
#include <memory>

namespace abf::nv {

enum class Mode : uint32_t { Off, DLAA, Quality, Balanced, Performance, UltraPerformance };
enum class Reflex : uint32_t { Off, On, Boost };
enum class Marker : uint32_t {
    SimulationStart, SimulationEnd, RenderSubmitStart, RenderSubmitEnd,
    PresentStart, PresentEnd, Ping, ControllerInput
};

struct Settings {
    Mode mode = Mode::Off;
    Reflex reflex = Reflex::Off;
    uint32_t multiplier = 1; // 1=off, 2=FG, 3+ = MFG
    bool dynamicMFG = false;
    uint32_t fpsLimit = 0; // Reflex cap, also the dynamic FG target. 0 leaves auto-targeting enabled.
};
struct Capabilities {
    bool dlss = false, reflex = false, pcl = false, fg = false, dynamicMFG = false;
    uint32_t maxMultiplier = 1, minDimension = 0;
    bool vsyncFG = false;
    int dlssResult = -1, reflexResult = -1, fgResult = -1, pclResult = -1;
    uint32_t pingMessage = 0; // PC latency ping message for the host window procedure
};
struct Status {
    bool ready = false, proxy = false, reportValid = false;
    int result = 0; // negative values are host-side checks
    char message[192]{};
    uint32_t fgStatus = 0, presented = 0;
    uint64_t totalPresented = 0, evaluations = 0, framesTagged = 0;
    float gpuActiveMs = 0, renderLatencyMs = 0;
    Settings applied{};
    bool fgBound = false; // true only when a factory proxy observed creation
    uint64_t generated = 0; // extra presents from consecutive, correctly tagged FG frames only
};

// Use the same checks before changing engine AA and when presenting menu choices.
// Both dimensions zero means the caller has no backbuffer size information.
inline bool canGenerateFrames(const Capabilities& c, const Status& s,
                              uint32_t width = 0, uint32_t height = 0) {
    return s.ready && s.proxy && s.fgBound && c.fg && c.reflex && c.pcl &&
           c.maxMultiplier >= 2 && ((!width && !height) ||
               (width && height && width >= c.minDimension && height >= c.minDimension));
}

// Restrict a copy only. A different GPU or a temporary loss of the swapchain
// must not permanently erase the player's saved choices.
inline Settings supportedSettings(Settings requested, const Capabilities& c, const Status& s,
                                  uint32_t width = 0, uint32_t height = 0) {
    if (!s.ready) return {};
    if (!c.dlss || requested.mode > Mode::UltraPerformance) requested.mode = Mode::Off;
    if (!c.reflex || requested.reflex > Reflex::Boost) requested.reflex = Reflex::Off;
    if (!c.reflex || requested.fpsLimit > 1000) requested.fpsLimit = 0;
    if (!canGenerateFrames(c, s, width, height) || requested.reflex == Reflex::Off ||
        !requested.multiplier || requested.multiplier > c.maxMultiplier ||
        (requested.dynamicMFG && !c.dynamicMFG)) {
        requested.multiplier = 1;
        requested.dynamicMFG = false;
    }
    return requested;
}

struct Dimensions {
    uint32_t width = 0, height = 0, minWidth = 0, minHeight = 0, maxWidth = 0, maxHeight = 0;
};
struct Texture {
    ID3D12Resource* resource = nullptr;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    uint32_t width = 0, height = 0, x = 0, y = 0; // zero width/height = full texture
    bool validUntilPresent = false; // true ONLY if actual contents/state survive until Present
};
struct Camera {
    // Row-major, row-vector convention. Both transforms exclude projection jitter.
    // The backend computes the inverses. All vectors must use the same basis.
    float viewToClip[16]{};
    float clipToPrevClip[16]{};
    float position[3]{}, right[3]{1,0,0}, up[3]{0,1,0}, forward[3]{0,0,1};
    float jitterX = 0, jitterY = 0; // input pixel offsets
    float mvScaleX = 1, mvScaleY = 1; // normalized UV offset = velocity.xy * scale
    float nearZ = 0.1f, farZ = 100000.f, verticalFov = 0, aspect = 0;
    bool reversedZ = true, reset = false, dilated = false, jitteredVelocity = false;
};
struct Frame {
    Texture color{}, depth{}, velocity{}, output{}, exposure{};
    Camera camera{};
    bool hdr = true; // true for scene-linear HDR input, independent of monitor HDR
    float preExposure = 1.f;
};

class Backend final {
public:
    Backend();
    ~Backend();
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;
    // Absolute paths. Call before creating the game's presentation swapchain.
    bool init(const wchar_t* sdkDir, const wchar_t* logDir = nullptr);
    // Standalone callers default to the local test adapter. Only the retail
    // game host passes false, using its existing D3D12 device without fallback.
    bool setDevice(ID3D12Device* nativeDevice, bool labOnly = true);
    // Replace an OWNED COM reference with its proxy. Do not release the old reference.
    // Prefer a proxy factory creating the swapchain over upgrading an existing chain.
    template<class T> bool upgrade(T*& owned) {
        void* p = owned;
        if (!upgradeRaw(p)) return false;
        owned = static_cast<T*>(p);
        return true;
    }
    // Notify on initial swapchain and replacements. Null detaches after GPU idle.
    // Rebinding disables FG. Reapply the desired configuration after a valid bind.
    bool bindSwapchain(IDXGISwapChain* proxy);
    Capabilities capabilities() const;
    Status status() const;
    bool configure(const Settings& settings);
    bool optimal(Mode mode, uint32_t width, uint32_t height, Dimensions& result);
    // Call once immediately before input sampling. begin() performs Reflex Sleep,
    // even with low latency disabled. Carry the same ID across simulation, rendering
    // and Present. Starting six newer frames expires this SDK token.
    bool begin(uint32_t frameId);
    bool mark(uint32_t frameId, Marker marker);
    // Call once on the direct command list. With Mode::Off and FG enabled,
    // only camera, depth and velocity are required.
    // Host restores command-list state on return, even on failure.
    bool evaluate(uint32_t frameId, ID3D12GraphicsCommandList* cmd, const Frame& frame);
    bool hudless(uint32_t frameId, ID3D12GraphicsCommandList* cmd, const Texture& color);
    // Optional UI coverage mask or premultiplied color and alpha, at output size.
    bool ui(uint32_t frameId, ID3D12GraphicsCommandList* cmd, const Texture& buffer, bool alphaOnly);
    // Call after proxy Present and PresentEnd marker, on the presenting thread.
    bool afterPresent(uint32_t frameId);
    // Host waits for GPU idle first. Call explicitly outside DllMain.
    void shutdown();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool upgradeRaw(void*& owned);
};
} // namespace abf::nv

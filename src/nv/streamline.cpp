#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "streamline.h"
#include "device.h"
#include <DirectXMath.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <string>
#include <array>
#include <algorithm>

#pragma warning(push, 0)
#include <sl_helpers.h>
#include <sl_security.h>
#pragma warning(pop)

namespace abf::nv {
using Microsoft::WRL::ComPtr;

namespace {
constexpr char kProject[] = "4700fb49-efc9-4093-adad-6a46e6b137bf";
constexpr sl::Feature kFeatures[] = {
    sl::kFeatureDLSS, sl::kFeatureReflex, sl::kFeaturePCL, sl::kFeatureDLSS_G
};
constexpr sl::DLSSMode quality(Mode m) {
    switch (m) {
    case Mode::DLAA: return sl::DLSSMode::eDLAA;
    case Mode::Quality: return sl::DLSSMode::eMaxQuality;
    case Mode::Balanced: return sl::DLSSMode::eBalanced;
    case Mode::Performance: return sl::DLSSMode::eMaxPerformance;
    case Mode::UltraPerformance: return sl::DLSSMode::eUltraPerformance;
    default: return sl::DLSSMode::eOff;
    }
}
bool needFG(const Settings& s) { return s.multiplier > 1 || s.dynamicMFG; }
sl::Boolean boolean(bool b) { return b ? sl::eTrue : sl::eFalse; }
bool matrix(const float* src, sl::float4x4& out, sl::float4x4& inverse) {
    using namespace DirectX;
    XMFLOAT4X4 m(src);
    XMVECTOR det;
    const auto inv = XMMatrixInverse(&det, XMLoadFloat4x4(&m));
    const float d = XMVectorGetX(det);
    if (!std::isfinite(d) || d == 0.f || XMMatrixIsNaN(inv) || XMMatrixIsInfinite(inv)) return false;
    XMFLOAT4X4 i;
    XMStoreFloat4x4(&i, inv);
    static_assert(sizeof(i) == sizeof(out));
    std::memcpy(&out, &m, sizeof(m));
    std::memcpy(&inverse, &i, sizeof(i));
    return true;
}
bool makeConstants(const Camera& c, sl::Constants& out, bool reset) {
    if (!matrix(c.viewToClip, out.cameraViewToClip, out.clipToCameraView) ||
        !matrix(c.clipToPrevClip, out.clipToPrevClip, out.prevClipToClip)) return false;
    for (const auto* v : {c.position, c.forward, c.up, c.right})
        for (int i=0; i<3; ++i) if (!std::isfinite(v[i])) return false;
    for (float x : {c.jitterX, c.jitterY, c.mvScaleX, c.mvScaleY,
                    c.nearZ, c.farZ, c.verticalFov, c.aspect}) if (!std::isfinite(x)) return false;
    if (c.nearZ<=0 || c.farZ<=c.nearZ || c.verticalFov<=0 || c.verticalFov>=DirectX::XM_PI ||
        c.aspect<=0 || !c.mvScaleX || !c.mvScaleY) return false;
    auto v3=[](const float* v){ return sl::float3(v[0], v[1], v[2]); };
    out.cameraNear=c.nearZ;
    out.cameraFar=c.farZ;
    out.cameraFOV=c.verticalFov;
    out.cameraAspectRatio=c.aspect;
    out.cameraPos=v3(c.position);
    out.cameraFwd=v3(c.forward);
    out.cameraUp=v3(c.up);
    out.cameraRight=v3(c.right);
    out.cameraPinholeOffset={0,0};
    out.jitterOffset={c.jitterX,c.jitterY};
    out.mvecScale={c.mvScaleX,c.mvScaleY};
    out.depthInverted=boolean(c.reversedZ);
    out.cameraMotionIncluded=sl::eTrue;
    out.motionVectors3D=sl::eFalse;
    out.motionVectorsDilated=boolean(c.dilated);
    out.motionVectorsJittered=boolean(c.jitteredVelocity);
    out.reset=boolean(reset || c.reset);
    return true;
}
struct Tagged {
    sl::Resource resource{};
    sl::Extent extent{};
    sl::ResourceTag tag{};
    bool fill(const Texture& t, sl::BufferType type, bool forPresent, bool evaluated) {
        if (!t.resource) return false;
        auto desc = t.resource->GetDesc();
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.SampleDesc.Count != 1 ||
            desc.DepthOrArraySize != 1 || (!t.width != !t.height)) return false;
        extent = {t.y, t.x, t.width ? t.width : uint32_t(desc.Width), t.height ? t.height : desc.Height};
        if (uint64_t(extent.left)+extent.width > desc.Width || uint64_t(extent.top)+extent.height > desc.Height)
            return false;
        if (type == sl::kBufferTypeScalingOutputColor &&
            !(desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) return false;
        resource = {sl::ResourceType::eTex2d, t.resource, uint32_t(t.state)};
        auto lifetime = evaluated ? sl::eValidUntilEvaluate : sl::eOnlyValidNow;
        if (forPresent && t.validUntilPresent) lifetime = sl::eValidUntilPresent;
        tag = {&resource, type, lifetime, &extent};
        return true;
    }
};
}

struct Backend::Impl {
    mutable std::mutex lock;
    HMODULE module{};
    bool initialized = false, reset = true, factoryReady = false;
    ComPtr<ID3D12Device> device;
    LUID luid{};
    std::wstring pluginDir, logDir;
    const wchar_t* paths[1]{};
    Capabilities cap{};
    Status stat{};
    sl::ViewportHandle viewport{0u};
    struct FrameSlot {
        sl::FrameToken* handle=nullptr;
        bool constants=false;
        bool fgInputs=false;
    };
    std::array<FrameSlot,sl::MAX_FRAMES_IN_FLIGHT> tokens{};
    bool reflexPlugin=false, continuousFG=false;
    uint32_t lastTagged=0, lastFG=0;
    uint32_t lastSize[4]{};
    SL_FUN_DECL(slInit);
    SL_FUN_DECL(slShutdown);
    SL_FUN_DECL(slSetD3DDevice);
    SL_FUN_DECL(slIsFeatureSupported);
    SL_FUN_DECL(slGetFeatureFunction);
    SL_FUN_DECL(slGetNativeInterface);
    SL_FUN_DECL(slUpgradeInterface);
    SL_FUN_DECL(slGetNewFrameToken);
    SL_FUN_DECL(slSetTagForFrame);
    SL_FUN_DECL(slSetConstants);
    SL_FUN_DECL(slEvaluateFeature);
    SL_FUN_DECL(slFreeResources);
    SL_FUN_DECL(slDLSSSetOptions);
    SL_FUN_DECL(slDLSSGetOptimalSettings);
    SL_FUN_DECL(slDLSSGSetOptions);
    SL_FUN_DECL(slDLSSGGetState);
    SL_FUN_DECL(slReflexSetOptions);
    SL_FUN_DECL(slReflexGetState);
    SL_FUN_DECL(slReflexSleep);
    SL_FUN_DECL(slPCLSetMarker);
    SL_FUN_DECL(slPCLSetOptions);
    SL_FUN_DECL(slPCLGetState);

    bool error(const char* msg, int code = -1) {
        std::snprintf(stat.message, sizeof(stat.message), "%s", msg);
        stat.result = code;
        return false;
    }
    void clearError() {
        stat.result = 0;
        stat.message[0] = 0;
    }
    bool ok(sl::Result r, const char* name) {
        if (r == sl::Result::eOk) return true;
        stat.result = int(r);
        std::snprintf(stat.message, sizeof(stat.message), "%s: %s", name, sl::getResultAsStr(r));
        return false;
    }
    template<class T> bool import(T*& addr, const char* name) {
        // GetProcAddress returns FARPROC. Copy the representation, avoiding
        // calling-convention warnings on the x64 SDK's C entry points.
        const auto proc = GetProcAddress(module, name);
        static_assert(sizeof(addr) == sizeof(proc));
        if (!proc) return error(name, -2);
        std::memcpy(&addr, &proc, sizeof(proc));
        return true;
    }
    template<class T> bool resolve(sl::Feature f, T*& addr, const char* name, int& res) {
        void* raw{};
        res = int(slGetFeatureFunction(f, name, raw));
        addr = reinterpret_cast<T*>(raw);
        return res == int(sl::Result::eOk) && addr;
    }
    sl::FrameToken* token(uint32_t id) {
        auto t = tokens[id % tokens.size()].handle;
        if (!stat.ready || !t || uint32_t(*t) != id) {
            error("No live token for frame", -3);
            return nullptr;
        }
        return t;
    }
    bool fgState(bool countFrame=false,uint32_t id=0) {
        sl::DLSSGState g{};
        auto res = slDLSSGGetState(viewport, g, nullptr);
        cap.fgResult = int(res);
        if (!ok(res, "slDLSSGGetState")) {
            continuousFG=false;
            stat.presented=0;
            return false;
        }
        cap.maxMultiplier = g.numFramesToGenerateMax == UINT32_MAX ? 1u : 1u + g.numFramesToGenerateMax;
        cap.minDimension = g.minWidthOrHeight;
        cap.vsyncFG = g.bIsVsyncSupportAvailable == sl::eTrue;
        cap.dynamicMFG = cap.maxMultiplier >= 2 && g.bIsDynamicMFGSupported == sl::eTrue;
        stat.fgStatus = uint32_t(g.status);
        stat.presented = g.numFramesActuallyPresented;
        stat.totalPresented += g.numFramesActuallyPresented;
        // SL reports a delta since the last query. During loading, mode changes
        // and missed Presents this may include multiple real, untracked frames.
        // Only consecutive, correctly tagged FG frames can establish generation.
        bool active=countFrame && needFG(stat.applied) && !stat.fgStatus;
        auto maximum=stat.applied.dynamicMFG ? cap.maxMultiplier : stat.applied.multiplier;
        if (active && continuousFG && lastFG+1u==id && stat.presented>1 &&
            stat.presented<=maximum) stat.generated += stat.presented-1;
        continuousFG=active;
        lastFG=id;
        return true;
    }
    bool reflexOptions(const Settings& s) {
        if (!reflexPlugin) return true;
        sl::ReflexOptions r{};
        r.mode = s.reflex == Reflex::Boost ? sl::eLowLatencyWithBoost :
                 s.reflex == Reflex::On ? sl::eLowLatency : sl::eOff;
        r.frameLimitUs = s.fpsLimit ? (1000000u+s.fpsLimit-1u) / s.fpsLimit : 0;
        return ok(slReflexSetOptions(r), "slReflexSetOptions");
    }
    bool fgOptions(const Settings& s) {
        if (!cap.fg) return true;
        sl::DLSSGOptions g{};
        g.mode = s.dynamicMFG ? sl::DLSSGMode::eDynamic :
                 needFG(s) ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
        g.numFramesToGenerate = s.multiplier > 1 ? s.multiplier-1 : 1;
        if (s.dynamicMFG) g.dynamicTargetFrameRate=float(s.fpsLimit);
        return ok(slDLSSGSetOptions(viewport, g), "slDLSSGSetOptions");
    }
};

Backend::Backend() : impl_(std::make_unique<Impl>()) {}
Backend::~Backend() = default; // The host explicitly calls shutdown outside the loader lock.

bool Backend::init(const wchar_t* sdkDir, const wchar_t* logDir) {
    auto& i = *impl_;
    std::lock_guard guard(i.lock);
    if (i.initialized || i.module) return i.error("Streamline was already loaded");
    if (!sdkDir || !std::filesystem::path(sdkDir).is_absolute() ||
        (logDir && !std::filesystem::path(logDir).is_absolute()))
        return i.error("Absolute SDK and log paths required");
    i.stat = {};
    i.cap = {};
    i.pluginDir = sdkDir;
    i.paths[0] = i.pluginDir.c_str();
    i.logDir = logDir ? logDir : L"";
    const auto dll = std::filesystem::path(sdkDir) / L"sl.interposer.dll";
    if (GetModuleHandleW(L"sl.interposer.dll")) return i.error("A Streamline host is already active");
    if (!sl::security::verifyEmbeddedSignature(dll.c_str()))
        return i.error("NVIDIA interposer signature validation failed");
    i.module = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!i.module) return i.error("Cannot load NVIDIA interposer");
#define ABF_IMPORT(fn) if (!i.import(i.fn, #fn)) return false
    ABF_IMPORT(slInit);
    ABF_IMPORT(slShutdown);
    ABF_IMPORT(slSetD3DDevice);
    ABF_IMPORT(slIsFeatureSupported);
    ABF_IMPORT(slGetFeatureFunction);
    ABF_IMPORT(slGetNativeInterface);
    ABF_IMPORT(slUpgradeInterface);
    ABF_IMPORT(slGetNewFrameToken);
    ABF_IMPORT(slSetTagForFrame);
    ABF_IMPORT(slSetConstants);
    ABF_IMPORT(slEvaluateFeature);
    ABF_IMPORT(slFreeResources);
#undef ABF_IMPORT
    sl::Preferences p{};
    p.pathsToPlugins = i.paths;
    p.numPathsToPlugins = 1;
    p.pathToLogsAndData = logDir ? i.logDir.c_str() : nullptr;
    p.flags = sl::PreferenceFlags::eUseManualHooking | sl::PreferenceFlags::eUseDXGIFactoryProxy |
              sl::PreferenceFlags::eUseFrameBasedResourceTagging | sl::PreferenceFlags::eDisableCLStateTracking |
              sl::PreferenceFlags::eDisableDebugText;
    p.showConsole = false;
    p.logLevel = logDir ? sl::LogLevel::eDefault : sl::LogLevel::eOff;
    p.renderAPI = sl::RenderAPI::eD3D12;
    p.featuresToLoad = kFeatures;
    p.numFeaturesToLoad = uint32_t(std::size(kFeatures));
    p.engine = sl::EngineType::eCustom;
    p.engineVersion = "1.0.0";
    p.projectId = kProject;
    i.initialized = i.ok(i.slInit(p, sl::kSDKVersion), "slInit");
    return i.initialized;
}

bool Backend::setDevice(ID3D12Device* device, bool labOnly) {
    auto& i = *impl_;
    std::lock_guard guard(i.lock);
    if (!i.initialized || i.stat.ready) return i.error("Invalid setDevice sequence");
    DXGI_ADAPTER_DESC1 desc{};
    if (!inspectDevice(device, labOnly, desc)) return i.error("D3D12 adapter rejected by device policy");
    i.device = device;
    i.luid = desc.AdapterLuid;
    if (!i.ok(i.slSetD3DDevice(device), "slSetD3DDevice")) return false;
    sl::AdapterInfo info{};
    info.deviceLUID = reinterpret_cast<uint8_t*>(&i.luid);
    info.deviceLUIDSizeInBytes = sizeof(i.luid);
    auto& c = i.cap;
    auto support = [&](sl::Feature f, int& result) {
        result = int(i.slIsFeatureSupported(f, info));
        return result == int(sl::Result::eOk);
    };
#define ABF_RESOLVE(f,fn,result) i.resolve(f, i.fn, #fn, result)
    c.dlss = support(sl::kFeatureDLSS, c.dlssResult) &&
        ABF_RESOLVE(sl::kFeatureDLSS, slDLSSSetOptions, c.dlssResult) &&
        ABF_RESOLVE(sl::kFeatureDLSS, slDLSSGetOptimalSettings, c.dlssResult);
    c.reflex = support(sl::kFeatureReflex, c.reflexResult) &&
        ABF_RESOLVE(sl::kFeatureReflex, slReflexGetState, c.reflexResult) &&
        ABF_RESOLVE(sl::kFeatureReflex, slReflexSetOptions, c.reflexResult) &&
        ABF_RESOLVE(sl::kFeatureReflex, slReflexSleep, c.reflexResult);
    c.pcl = support(sl::kFeaturePCL, c.pclResult) &&
        ABF_RESOLVE(sl::kFeaturePCL, slPCLSetMarker, c.pclResult) &&
        ABF_RESOLVE(sl::kFeaturePCL, slPCLSetOptions, c.pclResult) &&
        ABF_RESOLVE(sl::kFeaturePCL, slPCLGetState, c.pclResult);
    c.fg = support(sl::kFeatureDLSS_G, c.fgResult) &&
        ABF_RESOLVE(sl::kFeatureDLSS_G, slDLSSGGetState, c.fgResult) &&
        ABF_RESOLVE(sl::kFeatureDLSS_G, slDLSSGSetOptions, c.fgResult);
#undef ABF_RESOLVE
    // PCL and Reflex can also be available on hardware without RTX features.
    // Never opt such a device into the renderer just for its latency markers.
    if (!c.dlss && !c.fg) return i.error("No supported RTX feature on the game's device");
    if (c.reflex) {
        sl::ReflexState state{};
        c.reflexResult = int(i.slReflexGetState(state));
        i.reflexPlugin = !c.reflexResult;
        c.reflex = i.reflexPlugin && state.lowLatencyAvailable;
        if (!i.reflexOptions({})) {
            c.reflexResult = i.stat.result;
            c.reflex = i.reflexPlugin = false;
        }
    }
    if (c.pcl) {
        c.pclResult = int(i.slPCLSetOptions(sl::PCLOptions{}));
        c.pcl = !c.pclResult;
        sl::PCLState pcl{};
        if (c.pcl) {
            c.pclResult = int(i.slPCLGetState(pcl));
            c.pcl = !c.pclResult;
            if (c.pcl) c.pingMessage = pcl.statsWindowMessage;
        }
    }
    c.fg = c.fg && c.reflex && c.pcl && i.fgState() && c.maxMultiplier >= 2;
    if (!c.dlss && !c.fg) return i.error("No usable DLSS or frame generation on the game's device");
    i.stat.ready = true;
    i.clearError();
    return true;
}

bool Backend::upgradeRaw(void*& owned) {
    auto& i = *impl_;
    std::lock_guard guard(i.lock);
    if (!owned || !i.stat.ready || !i.cap.fg) return i.error("No FG interface available to upgrade");
    void* proxy = owned;
    if (!i.ok(i.slUpgradeInterface(&proxy), "slUpgradeInterface")) return false;
    if (proxy == owned || !proxy) return i.error("Streamline did not return a proxy");
    ComPtr<IDXGIFactory> factory;
    if (SUCCEEDED(static_cast<IUnknown*>(owned)->QueryInterface(IID_PPV_ARGS(&factory))))
        i.factoryReady = true;
    // All supported SL 2.14 proxies take an additional reference to the native object.
    static_cast<IUnknown*>(owned)->Release();
    owned = proxy;
    return true;
}

bool Backend::bindSwapchain(IDXGISwapChain* proxy) {
    auto& i = *impl_;
    std::lock_guard guard(i.lock);
    if (!i.stat.ready) return i.error("No active device");
    // Do not leave the previous swapchain advertised after a failed replacement.
    if (needFG(i.stat.applied) && !i.fgOptions({})) return false;
    i.stat.applied.multiplier = 1;
    i.stat.applied.dynamicMFG = false;
    i.stat.proxy = false;
    i.stat.fgBound = false;
    i.continuousFG = false;
    i.stat.presented = 0;
    i.reset = true;
    if (!proxy) return true;
    if (!i.cap.fg) return i.error("Frame generation unavailable on this device");
    ComPtr<IDXGISwapChain> native;
    void* raw = nullptr;
    if (!i.ok(i.slGetNativeInterface(proxy, &raw), "slGetNativeInterface")) return false;
    native.Attach(static_cast<IDXGISwapChain*>(raw));
    if (!native || native.Get() == proxy) return i.error("Expected a Streamline swapchain proxy");
    ComPtr<ID3D12Device> dev;
    if (FAILED(native->GetDevice(IID_PPV_ARGS(&dev))) || !dev ||
        !detail::sameLuid(dev->GetAdapterLuid(), i.luid))
        return i.error("Swapchain belongs to another device");
    i.stat.proxy = true;
    if (i.factoryReady && i.cap.fg) {
        if (!i.fgState()) return false;
        if (i.cap.maxMultiplier < 2) return i.error("No supported frame generation multiplier");
        i.stat.fgBound = true;
    }
    i.clearError();
    return true;
}

Capabilities Backend::capabilities() const {
    std::lock_guard guard(impl_->lock);
    return impl_->cap;
}
Status Backend::status() const {
    std::lock_guard guard(impl_->lock);
    return impl_->stat;
}

bool Backend::configure(const Settings& s) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    if (!i.stat.ready) return i.error("Not ready");
    const auto& c=i.cap;
    if (s.mode > Mode::UltraPerformance || s.reflex > Reflex::Boost ||
        s.multiplier < 1 || s.fpsLimit > 1000) return i.error("Invalid settings");
    if (s.mode != Mode::Off && !c.dlss) return i.error("DLSS not supported");
    if ((s.reflex != Reflex::Off && !c.reflex) || (s.fpsLimit && !i.reflexPlugin))
        return i.error("Reflex not supported");
    if (needFG(s)) {
        if (!i.stat.fgBound || !c.fg) return i.error("FG requires creation by Streamline DXGI factory");
        if (s.reflex == Reflex::Off || !c.pcl) return i.error("FG requires Reflex and PCL");
        if (s.dynamicMFG && !c.dynamicMFG) return i.error("Dynamic MFG unavailable");
        if (s.multiplier > c.maxMultiplier) return i.error("Multiplier exceeds reported capability");
    }
    const Settings old = i.stat.applied;
    const bool fgChange = old.multiplier!=s.multiplier || old.dynamicMFG!=s.dynamicMFG ||
                          (s.dynamicMFG && old.fpsLimit!=s.fpsLimit);
    const bool reflexChange = old.reflex!=s.reflex || old.fpsLimit!=s.fpsLimit;
    if (fgChange && needFG(old) && !needFG(s) && !i.fgOptions(s)) return false;
    if (reflexChange && !i.reflexOptions(s)) {
        if (fgChange && needFG(old)) i.fgOptions(old);
        return false;
    }
    if (fgChange && needFG(s) && !i.fgOptions(s)) {
        if (reflexChange) i.reflexOptions(old);
        return false;
    }
    if (old.mode != Mode::Off && s.mode == Mode::Off) {
        if (!i.ok(i.slDLSSSetOptions(i.viewport, sl::DLSSOptions{}), "Disable DLSS")) {
            if (fgChange) i.fgOptions(old);
            if (reflexChange) i.reflexOptions(old);
            return false;
        }
    }
    i.stat.applied = s;
    if (fgChange) i.continuousFG=false;
    i.reset = i.reset || old.mode != s.mode || needFG(old) != needFG(s);
    i.clearError();
    return true;
}

bool Backend::optimal(Mode mode, uint32_t width, uint32_t height, Dimensions& result) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    if (!i.stat.ready || !i.cap.dlss || !width || !height ||
        mode == Mode::Off || mode > Mode::UltraPerformance) return i.error("Invalid optimal settings request");
    sl::DLSSOptions o{};
    o.mode = quality(mode);
    o.outputWidth = width;
    o.outputHeight = height;
    sl::DLSSOptimalSettings d{};
    if (!i.ok(i.slDLSSGetOptimalSettings(o, d), "slDLSSGetOptimalSettings")) return false;
    if (!d.optimalRenderWidth || !d.optimalRenderHeight) return i.error("No optimal size");
    result = {d.optimalRenderWidth, d.optimalRenderHeight, d.renderWidthMin, d.renderHeightMin,
              d.renderWidthMax, d.renderHeightMax};
    return true;
}

bool Backend::begin(uint32_t frameId) {
    auto& i=*impl_;
    std::unique_lock guard(i.lock);
    if (!i.stat.ready) return i.error("Not ready");
    auto& slot = i.tokens[frameId % i.tokens.size()];
    if (slot.handle && uint32_t(*slot.handle) == frameId) return i.error("Duplicate begin");
    slot={};
    if (!i.ok(i.slGetNewFrameToken(slot.handle, &frameId), "slGetNewFrameToken") || !slot.handle) return false;
    if (i.reflexPlugin) {
        // No lock held across driver sleep. The host joins frame threads before shutdown.
        auto* token = slot.handle;
        guard.unlock();
        auto res = i.slReflexSleep(*token);
        guard.lock();
        if (!i.ok(res, "slReflexSleep")) return false;
    }
    return true;
}

bool Backend::mark(uint32_t id, Marker marker) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    auto* t=i.token(id);
    if (!t) return false;
    if (!i.cap.pcl) return true;
    static constexpr sl::PCLMarker markers[] = {
        sl::PCLMarker::eSimulationStart, sl::PCLMarker::eSimulationEnd,
        sl::PCLMarker::eRenderSubmitStart, sl::PCLMarker::eRenderSubmitEnd,
        sl::PCLMarker::ePresentStart, sl::PCLMarker::ePresentEnd,
        sl::PCLMarker::ePCLatencyPing, sl::PCLMarker::eControllerInputSample
    };
    if (uint32_t(marker)>=std::size(markers)) return i.error("Invalid marker");
    return i.ok(i.slPCLSetMarker(markers[uint32_t(marker)],*t),"slPCLSetMarker");
}

bool Backend::evaluate(uint32_t id, ID3D12GraphicsCommandList* cmd, const Frame& frame) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    auto* t=i.token(id);
    if (!t) return false;
    const bool sr=i.stat.applied.mode != Mode::Off, fg=needFG(i.stat.applied);
    if (!sr && !fg) return true;
    auto& slot=i.tokens[id % i.tokens.size()];
    if (slot.constants) return i.error("Duplicate frame evaluation");
    if (!cmd || cmd->GetType()!=D3D12_COMMAND_LIST_TYPE_DIRECT) return i.error("Expected direct command list");
    Tagged depth, motion, color, output, exposure;
    if (!depth.fill(frame.depth, sl::kBufferTypeDepth, fg, sr) ||
        !motion.fill(frame.velocity, sl::kBufferTypeMotionVectors, fg, sr))
        return i.error("Invalid depth or motion vectors");
    if (sr) {
        if (!color.fill(frame.color, sl::kBufferTypeScalingInputColor, false, true) ||
            !output.fill(frame.output, sl::kBufferTypeScalingOutputColor, false, true) ||
            frame.color.resource == frame.output.resource ||
            !color.extent.isSameRes(depth.extent) ||
            (!color.extent.isSameRes(motion.extent) && !output.extent.isSameRes(motion.extent)) ||
            color.extent.width>output.extent.width || color.extent.height>output.extent.height ||
            (i.stat.applied.mode==Mode::DLAA && !color.extent.isSameRes(output.extent)))
            return i.error("Invalid SR input/output sizes, states or UAV capability");
        if (frame.exposure.resource &&
            (!exposure.fill(frame.exposure,sl::kBufferTypeExposure,false,true) ||
             exposure.extent.width!=1 || exposure.extent.height!=1))
            return i.error("Exposure must be 1x1");
        if (!std::isfinite(frame.preExposure) || frame.preExposure <= 0)
            return i.error("Invalid pre-exposure");
    }
    uint32_t dim[] = {depth.extent.width,depth.extent.height,output.extent.width,output.extent.height};
    sl::Constants constants{};
    if (!makeConstants(frame.camera, constants, i.reset || id!=i.lastTagged+1u ||
                      !std::equal(std::begin(dim),std::end(dim),i.lastSize)))
        return i.error("Missing/invalid camera constants");
    i.reset = true;
    if (sr) {
        sl::DLSSOptions o{};
        o.mode = quality(i.stat.applied.mode);
        o.colorBuffersHDR = boolean(frame.hdr);
        o.outputWidth = output.extent.width;
        o.outputHeight = output.extent.height;
        o.preExposure = frame.preExposure;
        o.useAutoExposure = boolean(!frame.exposure.resource);
        if (!i.ok(i.slDLSSSetOptions(i.viewport,o),"slDLSSSetOptions")) return false;
    }
    if (!i.ok(i.slSetConstants(constants,*t,i.viewport), "slSetConstants")) return false;
    slot.constants=true;
    sl::ResourceTag tags[]={depth.tag,motion.tag,color.tag,output.tag,exposure.tag};
    const uint32_t count=sr ? (frame.exposure.resource ? 5u : 4u) : 2u;
    if (!i.ok(i.slSetTagForFrame(*t,i.viewport,tags,count,cmd), "slSetTagForFrame")) return false;
    if (sr) {
        const sl::BaseStructure* input[]={&i.viewport};
        if (!i.ok(i.slEvaluateFeature(sl::kFeatureDLSS,*t,input,1,cmd),"slEvaluateFeature")) return false;
        ++i.stat.evaluations;
    }
    ++i.stat.framesTagged;
    slot.fgInputs=fg;
    i.lastTagged=id;
    std::copy(std::begin(dim), std::end(dim), i.lastSize);
    i.reset = false;
    return true;
}

bool Backend::hudless(uint32_t id, ID3D12GraphicsCommandList* cmd, const Texture& color) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    auto* t=i.token(id);
    if (!t) return false;
    if (!needFG(i.stat.applied)) return true;
    Tagged hud;
    if (!cmd || !hud.fill(color,sl::kBufferTypeHUDLessColor,true,false))
        return i.error("Invalid HUD-less color");
    sl::Extent full{0,0,hud.extent.width,hud.extent.height};
    const sl::ResourceTag tags[]={
        hud.tag, {nullptr,sl::kBufferTypeBackbuffer,sl::eValidUntilPresent,&full}
    };
    return i.ok(i.slSetTagForFrame(*t,i.viewport,tags,2,cmd),"Tag HUD-less color");
}

bool Backend::ui(uint32_t id, ID3D12GraphicsCommandList* cmd, const Texture& buffer, bool alphaOnly) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    auto* t=i.token(id);
    if (!t) return false;
    if (!needFG(i.stat.applied)) return true;
    Tagged ui;
    const auto type=alphaOnly ? sl::kBufferTypeUIAlpha : sl::kBufferTypeUIColorAndAlpha;
    if (!cmd || !ui.fill(buffer,type,true,false)) return i.error("Invalid UI texture");
    return i.ok(i.slSetTagForFrame(*t,i.viewport,&ui.tag,1,cmd),"Tag UI");
}

bool Backend::afterPresent(uint32_t id) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    if (!i.token(id)) return false;
    auto& slot=i.tokens[id % i.tokens.size()];
    const bool hasInputs=slot.fgInputs;
    slot={};
    if (i.stat.fgBound) {
        if (!i.fgState(hasInputs,id)) return false;
        if (needFG(i.stat.applied) && i.stat.fgStatus) {
            if (!i.fgOptions({})) return false;
            i.stat.applied.multiplier=1;
            i.stat.applied.dynamicMFG=false;
            i.reset=true;
            return i.error("Runtime FG failure, see fgStatus", -4);
        }
    }
    if (i.reflexPlugin && (id%16)==0) {
        sl::ReflexState state{};
        i.stat.reportValid=false;
        if (!i.ok(i.slReflexGetState(state),"slReflexGetState")) return false;
        if (state.latencyReportAvailable) {
            uint64_t latest=0;
            for (const auto& v:state.frameReport) {
                if (!v.renderSubmitStartTime || v.gpuRenderEndTime <= v.renderSubmitStartTime ||
                    v.gpuRenderEndTime <= latest) continue;
                latest=v.gpuRenderEndTime;
                i.stat.gpuActiveMs=v.gpuActiveRenderTimeUs/1000.f;
                i.stat.renderLatencyMs=float(v.gpuRenderEndTime-v.renderSubmitStartTime)/1000.f;
                i.stat.reportValid=true;
            }
        }
    }
    return true;
}

void Backend::shutdown() {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    if (i.initialized) {
        if (i.stat.ready) {
            if (needFG(i.stat.applied)) i.fgOptions({});
            i.reflexOptions({});
            if (i.stat.evaluations) i.slFreeResources(sl::kFeatureDLSS, i.viewport);
        }
        i.ok(i.slShutdown(), "slShutdown");
    }
    if (i.module) FreeLibrary(i.module);
    i.device.Reset();
    i.stat.ready = false;
    i.stat.proxy = false;
    i.stat.fgBound = false;
    i.factoryReady = false;
    i.module = nullptr;
    i.initialized = false;
    i.reset = true;
    i.reflexPlugin = false;
    i.continuousFG = false;
    i.tokens.fill({});
}
} // namespace abf::nv

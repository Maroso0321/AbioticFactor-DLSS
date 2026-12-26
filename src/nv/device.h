#pragma once
#include "../target5080.h"
#include <d3d12.h>

namespace abf::nv {
namespace detail {
inline bool sameLuid(LUID a, LUID b) {
    return a.HighPart == b.HighPart && a.LowPart == b.LowPart;
}
inline bool restrictedToLab(bool requested) {
    return requested;
}
inline bool allowedAdapter(const DXGI_ADAPTER_DESC1& desc, LUID deviceLuid, bool labOnly) {
    if ((!deviceLuid.HighPart && !deviceLuid.LowPart) || !sameLuid(desc.AdapterLuid, deviceLuid))
        return false;
    if (restrictedToLab(labOnly)) return target5080::matches(desc);
    // The SDK, not a marketing name or a PCI device list, answers which RTX
    // features can run. Never try a second adapter when the game's is unusable.
    return desc.VendorId == 0x10de &&
           !(desc.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE));
}
}

// Read only the adapter behind an already-created native D3D12 device. The lab
// additionally requires that it is still the exact adapter at the pinned slot.
inline bool inspectDevice(ID3D12Device* nativeDevice, bool labOnly, DXGI_ADAPTER_DESC1& desc) {
    desc = {};
    if (!nativeDevice) return false;
    const LUID luid = nativeDevice->GetAdapterLuid();
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    if (detail::restrictedToLab(labOnly)) {
        if (FAILED(factory->EnumAdapters1(target5080::index, &adapter))) return false;
    } else if (FAILED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter)))) {
        return false;
    }
    return adapter && SUCCEEDED(adapter->GetDesc1(&desc)) && factory->IsCurrent() &&
           detail::allowedAdapter(desc, luid, labOnly);
}
} // namespace abf::nv

#pragma once
#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cwchar>

// Optional -AbfLimit30 regression run. Normal play uses the game adapter.
namespace target5080 {
inline constexpr UINT index = 0;

inline bool matches(const DXGI_ADAPTER_DESC1& d) {
    return !(d.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE))
        && d.VendorId == 0x10de && d.DeviceId == 0x2c02 && d.SubSysId == 0x209610de
        && std::wcscmp(d.Description, L"NVIDIA GeForce RTX 5080") == 0;
}
}

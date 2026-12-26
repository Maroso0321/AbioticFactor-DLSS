#pragma once
#include "game.h"
namespace abf {
inline bool drain(ID3D12CommandQueue* q) {
    ComPtr<ID3D12Fence> fence;
    if(!q || !device || FAILED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence))))return false;
    auto handle=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if (!handle) return false;
    const bool success=SUCCEEDED(q->Signal(fence.Get(),1)) && SUCCEEDED(fence->SetEventOnCompletion(1,handle)) &&
        WaitForSingleObject(handle,10000)==WAIT_OBJECT_0;
    CloseHandle(handle);
    return success;
}
}

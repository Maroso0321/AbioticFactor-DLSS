#pragma once
#include "streamline.h"

namespace abf::nv {

// All conversions use one ordered D3D12 direct queue. Inputs must already be readable
// by compute. The caller rebinds its PSO, root signature, descriptor heaps and arguments.
class Prepare final {
public:
    Prepare();
    ~Prepare();
    Prepare(const Prepare&) = delete;
    Prepare& operator=(const Prepare&) = delete;
    bool init(ID3D12Device* nativeDevice);
    // frame.color.x/y specify a sub-viewport. A null velocity is camera-only motion.
    bool convert(ID3D12GraphicsCommandList* cmd, ID3D12Resource* rawDepth,
                 ID3D12Resource* rawVelocity, uint32_t width, uint32_t height, Frame& frame);
    // Save this ID immediately after recording convert() on the same render thread.
    uint64_t ticket() const;
    // Call exactly once after submitting this conversion and the associated evaluation.
    // Safe to call on the presentation thread while later frames are being recorded.
    bool submitted(ID3D12CommandQueue* directQueue, uint64_t id);
    const char* error() const;
    // The caller must drain GPU work and stop calling the object before shutdown.
    void shutdown();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace abf::nv

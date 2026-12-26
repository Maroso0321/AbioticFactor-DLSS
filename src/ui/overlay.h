#pragma once
#include "menu.h"
#include <memory>

namespace abf::ui {
// One Overlay per game viewport. Initialize and shut down on the HWND owner
// thread, outside DllMain. Present and beforeResize are serialized internally.
class Overlay final {
public:
    Overlay() = default;
    ~Overlay();
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    bool init(HWND hwnd, ID3D12Device* device, ID3D12CommandQueue* queue, IDXGISwapChain3* chain);
    bool draw(nv::Settings& desired, const nv::Capabilities& caps, const nv::Status& status,
              float fps, RenderInfo render = {});
    void setVisible(bool enabled);
    void beforeResize();
    void shutdown();
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
} // namespace abf::ui

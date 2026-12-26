#pragma once
#include "../nv/streamline.h"

namespace abf::ui {
// Snapshot of the active viewport, independent of the settings being edited.
// Zero dimensions are unknown. adapterName is borrowed only during draw().
struct RenderInfo {
    uint32_t inputWidth = 0, inputHeight = 0;
    uint32_t outputWidth = 0, outputHeight = 0;
    bool automaticScale = false;
    const char* adapterName = nullptr; // UTF-8, current game's GPU only.
};

// Call between ImGui::NewFrame() and ImGui::Render() on the UI thread.
// The host owns input routing, persistence and actual application of changes.
// Returns true once when the player explicitly submits a new valid request.
bool draw(nv::Settings& desired, const nv::Capabilities& caps, const nv::Status& status,
          float fps, bool& visible, RenderInfo render = {});
} // namespace abf::ui

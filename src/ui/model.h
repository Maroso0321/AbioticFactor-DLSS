#pragma once
#include "menu.h"
#include <algorithm>

namespace abf::ui::detail {
using namespace abf::nv;

inline float fontPixels(uint32_t height) {
    return std::clamp(height / 64.f, 17.f, 28.f);
}

inline bool equal(const Settings& a, const Settings& b) {
    return a.mode == b.mode && a.reflex == b.reflex && a.multiplier == b.multiplier &&
           a.dynamicMFG == b.dynamicMFG && a.fpsLimit == b.fpsLimit;
}

inline float scalePercent(RenderInfo r) {
    if (!r.inputWidth || !r.inputHeight || !r.outputWidth || !r.outputHeight) return 0.f;
    return 100.f * std::min(float(r.inputWidth) / r.outputWidth, float(r.inputHeight) / r.outputHeight);
}

inline bool canGenerate(const Capabilities& c, const Status& s, RenderInfo r = {}) {
    return nv::canGenerateFrames(c, s, r.outputWidth, r.outputHeight);
}

// Private frame metadata. Never take focus or inspect other windows.
struct MenuFrame {
    double now;
    uint64_t opening;
    bool foreground;
};

bool drawMenu(Settings& desired, const Capabilities& caps, const Status& status,
              float fps, bool& visible, MenuFrame frame, RenderInfo render = {});

enum class Activity { Off, Pending, Confirmed, Background, Blocked };

struct ActivityMonitor {
    static constexpr double recent = 1.0;
    struct Counter {
        uint64_t value = 0;
        double changed = -2;

        bool sample(uint64_t next, double now, bool fresh) {
            if (fresh || next < value) changed = -2;
            else if (next > value) changed = now;
            value = next;
            return now >= changed && now - changed <= recent;
        }
    } sr, fg;
    Activity quality = Activity::Off, generation = Activity::Off;
    Settings applied{};
    MenuFrame previous{};
    bool ready = false, bound = false;

    void sample(const Status& s, MenuFrame frame) {
        // Counts belong to the entire SDK session, not this setting or menu opening.
        const bool fresh = !ready || !s.ready || previous.opening != frame.opening ||
                           frame.now < previous.now || frame.now - previous.now > recent;
        const bool connected = s.proxy && s.fgBound;
        const bool evaluated = sr.sample(s.evaluations, frame.now, fresh || applied.mode != s.applied.mode);
        const bool added = fg.sample(s.generated, frame.now,
            fresh || s.fgStatus || connected != bound || previous.foreground != frame.foreground ||
            !equal(applied, s.applied));
        quality = !s.ready || s.applied.mode == Mode::Off ? Activity::Off :
                  evaluated ? Activity::Confirmed : Activity::Pending;
        if (!s.ready) generation = Activity::Off;
        else if (s.result == -4 && s.fgStatus) generation = Activity::Blocked;
        else if (s.applied.multiplier <= 1 && !s.applied.dynamicMFG) generation = Activity::Off;
        else if (!connected || s.fgStatus) generation = Activity::Blocked;
        else if (added) generation = Activity::Confirmed;
        else generation = frame.foreground ? Activity::Pending : Activity::Background;
        ready = s.ready;
        bound = connected;
        applied = s.applied;
        previous = frame;
    }
};

inline void selectFG(Settings& edit, uint32_t multiplier, bool dynamic) {
    edit.multiplier = multiplier;
    edit.dynamicMFG = dynamic;
    if ((multiplier > 1 || dynamic) && edit.reflex == Reflex::Off)
        edit.reflex = Reflex::On;
}

inline void selectReflex(Settings& edit, Reflex value) {
    edit.reflex = value;
    if (value == Reflex::Off) selectFG(edit, 1, false);
}

// Clamp the draft only. Never rewrite a saved configuration on a transient loss of support.
inline void restrictDraft(Settings& edit, const Capabilities& c, const Status& s, RenderInfo r = {}) {
    edit = nv::supportedSettings(edit, c, s, r.outputWidth, r.outputHeight);
}

struct Editor {
    Settings draft{}, observed{}, normalized{};
    bool initialized = false;

    void sync(const Settings& desired, const Capabilities& caps, const Status& status, RenderInfo r = {}) {
        // Restore the requested setting after initialization or rebinding when
        // the user hasn't made an edit. Never clobber a pending manual choice.
        const bool refresh = !initialized || !equal(observed, desired) || equal(draft, normalized);
        normalized = observed = desired;
        if (status.ready) restrictDraft(normalized, caps, status, r);
        if (refresh) draft = normalized;
        else if (status.ready) restrictDraft(draft, caps, status, r);
        initialized = true;
    }

    bool needsApply(const Settings& desired, const Status& status) const {
        return status.ready && (!equal(draft, desired) || !equal(draft, status.applied));
    }
};
} // namespace abf::ui::detail

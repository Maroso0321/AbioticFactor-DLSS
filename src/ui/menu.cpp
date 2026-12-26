#include "model.h"
#include "imgui.h"

#include <cmath>
#include <cstdio>
#include <iterator>

namespace abf::ui {
namespace {
using namespace detail;
namespace ig = ImGui;

constexpr ImVec4 ink{0.91f, 0.95f, 0.95f, 1.f};
constexpr ImVec4 quiet{0.67f, 0.76f, 0.79f, 1.f};
constexpr ImVec4 accent{0.42f, 0.90f, 0.78f, 1.f};
constexpr ImVec4 amber{1.00f, 0.76f, 0.42f, 1.f};
constexpr ImVec4 panel{0.055f, 0.087f, 0.105f, 0.985f};
constexpr ImVec4 field{0.12f, 0.19f, 0.22f, 1.f};
constexpr ImVec4 hover{0.18f, 0.29f, 0.32f, 1.f};
constexpr ImVec4 pressed{0.12f, 0.38f, 0.36f, 1.f};

struct Theme {
    int colors = 0;
    void color(ImGuiCol id, ImVec4 value) {
        ig::PushStyleColor(id, value);
        ++colors;
    }
    explicit Theme(float em) {
        color(ImGuiCol_WindowBg, panel);
        color(ImGuiCol_PopupBg, panel);
        color(ImGuiCol_TitleBg, field);
        color(ImGuiCol_TitleBgActive, field);
        color(ImGuiCol_Text, ink);
        color(ImGuiCol_TextDisabled, quiet);
        color(ImGuiCol_Border, hover);
        color(ImGuiCol_Separator, hover);
        color(ImGuiCol_CheckMark, accent);
        color(ImGuiCol_NavCursor, accent);
        for (auto c : {ImGuiCol_Button, ImGuiCol_FrameBg, ImGuiCol_Header, ImGuiCol_Tab})
            color(c, field);
        for (auto c : {ImGuiCol_ButtonHovered, ImGuiCol_FrameBgHovered,
                       ImGuiCol_HeaderHovered, ImGuiCol_TabHovered})
            color(c, hover);
        for (auto c : {ImGuiCol_ButtonActive, ImGuiCol_FrameBgActive,
                       ImGuiCol_HeaderActive, ImGuiCol_TabSelected})
            color(c, pressed);
        color(ImGuiCol_TabSelectedOverline, accent);
        ig::PushStyleVar(ImGuiStyleVar_WindowPadding, {em, 0.8f * em});
        ig::PushStyleVar(ImGuiStyleVar_FramePadding, {0.65f * em, 0.34f * em});
        ig::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.55f * em, 0.48f * em});
        ig::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.20f * em);
        ig::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.38f * em);
        ig::PushStyleVar(ImGuiStyleVar_TabRounding, 0.22f * em);
    }
    ~Theme() {
        ig::PopStyleVar(6);
        ig::PopStyleColor(colors);
    }
};

struct State {
    Editor editor;
    ActivityMonitor activity;
    const ImGuiContext* context = nullptr;
    int lastFrame = -2;
    ImVec2 viewport{};
    bool escapeForEdit = false, focusFirst = false;
    ImGuiKey focusTab = ImGuiKey_None;
};

float smaller(float a, float b) { return a < b ? a : b; }

void note(const char* text, ImVec4 color = quiet) {
    ig::PushStyleColor(ImGuiCol_Text, color);
    ig::TextWrapped("%s", text);
    ig::PopStyleColor();
}

constexpr const char* modes[]{"Game default", "DLAA", "DLSS Quality", "DLSS Balanced",
                              "DLSS Performance", "DLSS Ultra Performance"};
constexpr const char* reflexModes[]{"Off", "On", "On + Boost"};
static_assert(std::size(modes) == static_cast<size_t>(Mode::UltraPerformance) + 1);
static_assert(std::size(reflexModes) == static_cast<size_t>(Reflex::Boost) + 1);

template<class T, size_t N>
const char* title(T value, const char* const (&names)[N]) {
    const auto index = static_cast<size_t>(value);
    return index < N ? names[index] : "Unknown";
}

template<class T, size_t N>
T choice(const char* id, T value, const char* const (&names)[N]) {
    ig::SetNextItemWidth(-1.f);
    if (ig::BeginCombo(id, title(value, names))) {
        for (size_t i = 0; i < N; ++i) {
            const auto candidate = static_cast<T>(i);
            const bool current = candidate == value;
            if (ig::Selectable(names[i], current)) value = candidate;
            if (current) ig::SetItemDefaultFocus();
        }
        ig::EndCombo();
    }
    return value;
}

void fgLabel(const Settings& s, char (&buf)[48]) {
    if (s.dynamicMFG) std::snprintf(buf, sizeof(buf), "Dynamic MFG");
    else if (s.multiplier > 1)
        std::snprintf(buf, sizeof(buf), "%ux %s", s.multiplier, s.multiplier == 2 ? "FG" : "MFG");
    else std::snprintf(buf, sizeof(buf), "Off");
}

void fgChoice(Settings& edit, const Capabilities& c) {
    char preview[48]{};
    fgLabel(edit, preview);
    ig::SetNextItemWidth(-1.f);
    if (ig::BeginCombo("##generation", preview)) {
        // Limit malformed SDK values to a finite menu. The UI never exceeds the reported maximum.
        for (uint32_t x = 1; x <= c.maxMultiplier && x <= 32; ++x) {
            Settings option{};
            option.multiplier = x;
            char label[48]{};
            fgLabel(option, label);
            const bool selected = !edit.dynamicMFG && edit.multiplier == x;
            if (ig::Selectable(label, selected)) selectFG(edit, x, false);
            if (selected) ig::SetItemDefaultFocus();
        }
        if (c.dynamicMFG) {
            if (ig::Selectable("Dynamic MFG", edit.dynamicMFG))
                selectFG(edit, 1, true);
            if (edit.dynamicMFG) ig::SetItemDefaultFocus();
        }
        ig::EndCombo();
    }
}

void error(const Status& s, bool diagnostic = false) {
    if (!s.result && !s.message[0]) return;
    const char* reason = s.result == -5 ? "Game anti-aliasing restored. No matching input." :
                         s.result == -4 ? "Frame generation stopped." :
                         s.result == -3 ? "Frame input missing." :
                         s.result == -2 ? "NVIDIA features could not start." :
                         "Check your graphics settings.";
    ig::PushStyleColor(ImGuiCol_Text, amber);
    ig::TextWrapped("%s  %s (%d)", reason, diagnostic ? "SDK result" : "F3 Diagnostics", s.result);
    ig::PopStyleColor();
    if (diagnostic && s.message[0])
        ig::TextWrapped("%.*s", static_cast<int>(sizeof(s.message)), s.message);
}

void measured(const Status& s, const ActivityMonitor& m) {
    if (!s.ready || (m.quality == Activity::Off && m.generation == Activity::Off)) return;
    const char* quality = s.applied.mode == Mode::DLAA ? "DLAA" : "DLSS";
    const char* generation = m.generation == Activity::Confirmed ? "Extra frames presented" :
                             m.generation == Activity::Background ? "FG unconfirmed in background" :
                             m.generation == Activity::Blocked ? "FG unavailable" :
                             m.generation == Activity::Pending ? "Waiting for extra frames" : "";
    const bool both = m.quality != Activity::Off && m.generation != Activity::Off;
    const bool pending = m.quality == Activity::Pending || m.generation == Activity::Pending ||
                         m.generation == Activity::Blocked || m.generation == Activity::Background;
    ig::PushStyleColor(ImGuiCol_Text, pending ? amber : accent);
    ig::TextWrapped("Last second    %s%s%s%s", m.quality == Activity::Off ? "" : quality,
                    m.quality == Activity::Confirmed ? " evaluated" :
                    m.quality == Activity::Pending ? " pending" : "",
                    both ? "    /    " : "", generation);
    ig::PopStyleColor();
}

void viewport(RenderInfo r) {
    if (r.adapterName && *r.adapterName)
        ig::TextWrapped("%s", r.adapterName);
    const float percent = scalePercent(r);
    if (percent > 0.f) {
        ig::TextWrapped("Render %ux%u   /   Output %ux%u   /   %s %.1f%%",
                        r.inputWidth, r.inputHeight, r.outputWidth, r.outputHeight,
                        r.automaticScale ? "Auto scale" : "Game scale", percent);
    } else if (r.outputWidth && r.outputHeight) {
        ig::TextWrapped("Output %ux%u   /   %s", r.outputWidth, r.outputHeight,
                        r.automaticScale ? "Auto scale pending" : "Render size unavailable");
    } else if (r.automaticScale) note("Auto scale pending");
}

void controlLabel(const char* label, float width) {
    if (ig::GetContentRegionAvail().x < 2.25f * width) {
        ig::TextUnformatted(label);
        return;
    }
    const float x = ig::GetCursorPosX();
    ig::AlignTextToFramePadding();
    ig::TextUnformatted(label);
    ig::SameLine(x + width);
}

void fgAvailability(const Settings& edit, const Capabilities& c, const Status& s, RenderInfo render) {
    if (!s.ready) note("Waiting for Streamline.");
    else if (!c.fg || c.maxMultiplier < 2) note("Frame generation is unavailable on this GPU.");
    else if (!s.proxy || !s.fgBound) note("Waiting for a compatible presentation path.", amber);
    else if (!c.reflex || !c.pcl) note("Frame generation needs Reflex and latency markers.", amber);
    else if (!canGenerate(c, s, render)) {
        ig::TextColored(amber, "Each output side must be at least %u px.", c.minDimension);
    } else if (edit.mode == Mode::Off && (edit.multiplier > 1 || edit.dynamicMFG))
        note("With scaling off, frame generation uses game TAA and Reflex.");
    else if (c.maxMultiplier == 2) note("This GPU supports 2x generation with Reflex.");
    else ig::TextDisabled("Up to %ux with Reflex%s", c.maxMultiplier,
                          c.dynamicMFG ? "   /   Dynamic MFG available" : "");
}

void controls(Editor& editor, const Capabilities& c, const Status& s,
              const ActivityMonitor& activity, float em, RenderInfo render) {
    auto& edit = editor.draft;
    ig::Spacing();
    viewport(render);
    if (!s.ready) note("NVIDIA features have not initialized.", amber);
    else {
        char fg[48]{};
        fgLabel(s.applied, fg);
        ig::TextColored(accent, "Applied");
        ig::SameLine();
        ig::TextWrapped("%s   /   Reflex %s   /   %s%s", title(s.applied.mode, modes),
                        title(s.applied.reflex, reflexModes),
                        s.applied.multiplier < 2 && !s.applied.dynamicMFG ? "FG " : "", fg);
        measured(s, activity);
        if (!equal(editor.observed, s.applied)) {
            const bool waitingFG = (editor.observed.dynamicMFG || editor.observed.multiplier > 1) &&
                                   !s.applied.dynamicMFG && s.applied.multiplier == 1;
            if (waitingFG && !activity.previous.foreground)
                note("Frame generation is paused while the window is inactive.", amber);
            else note("The requested settings are not active. Check F3 Diagnostics.", amber);
        }
    }
    error(s);
    ig::Separator();
    const float width = 10.4f * em;
    const bool generate = canGenerate(c, s, render);
    ig::BeginDisabled(!s.ready || !c.dlss);
    controlLabel("Image quality", width);
    edit.mode = choice("##quality", edit.mode, modes);
    ig::EndDisabled();
    if (!s.ready) note("Waiting for DLSS support information.");
    else if (!c.dlss) note("DLSS and DLAA are unavailable on this GPU.");
    else note("DLSS sets render scale automatically. DLAA uses native resolution.");

    ig::Spacing();
    ig::BeginDisabled(!s.ready || !c.reflex);
    controlLabel("NVIDIA Reflex", width);
    const auto reflex = choice("##reflex", edit.reflex, reflexModes);
    if (reflex != edit.reflex) selectReflex(edit, reflex);
    ig::EndDisabled();
    if (!s.ready) note("Waiting for Reflex support information.");
    else if (!c.reflex) note("Reflex is unavailable on this GPU.");
    else note("Boost keeps GPU clocks high and can increase power use.");

    ig::Spacing();
    ig::BeginDisabled(!generate);
    controlLabel("Frame generation", width);
    fgChoice(edit, c);
    ig::EndDisabled();
    fgAvailability(edit, c, s, render);

    ig::Spacing();
    ig::BeginDisabled(!s.ready || !c.reflex);
    controlLabel("Frame limit (FPS)", width);
    ig::SetNextItemWidth(-1.f);
    int limit = static_cast<int>(edit.fpsLimit);
    if (ig::InputInt("##limit", &limit, 1, 10))
        edit.fpsLimit = limit < 0 ? 0u : (limit > 1000 ? 1000u : static_cast<uint32_t>(limit));
    ig::EndDisabled();
    if (edit.dynamicMFG) note("Sets the Dynamic MFG target. Enter 0 for an automatic target.");
    else if (c.reflex) note("Enter 0 to disable the Reflex frame limit.");
}

void pageScroll();

bool settings(State& state, Settings& desired, const Capabilities& c, const Status& s, float em, RenderInfo render) {
    auto& editor = state.editor;
    const float footer = ig::GetFrameHeightWithSpacing() + ig::GetStyle().ItemSpacing.y;
    if (state.focusFirst) ig::SetKeyboardFocusHere();
    if (ig::BeginChild("##edit", {0, -footer}, ImGuiChildFlags_NavFlattened)) {
        controls(editor, c, s, state.activity, em, render);
        pageScroll();
    }
    state.focusFirst = false;
    ig::EndChild();
    ig::Separator();
    const float avail = ig::GetContentRegionAvail().x;
    const float button = smaller(6.5f * em, (avail - 2.f * ig::GetStyle().ItemSpacing.x) / 3.f);
    const bool resettable = !equal(editor.draft, Settings{});
    ig::BeginDisabled(!s.ready || !resettable);
    if (ig::Button("All off", {button, 0})) {
        editor.draft = {};
        state.focusFirst = ig::GetIO().NavVisible;
    }
    ig::EndDisabled();
    ig::SameLine();
    ig::BeginDisabled(!s.ready || equal(editor.draft, s.applied));
    if (ig::Button("Revert", {button, 0})) {
        editor.draft = s.applied;
        restrictDraft(editor.draft, c, s, render);
        state.focusFirst = ig::GetIO().NavVisible;
    }
    ig::EndDisabled();
    ig::SameLine();
    const bool apply = editor.needsApply(desired, s);
    ig::BeginDisabled(!apply);
    ig::PushStyleColor(ImGuiCol_Button, accent);
    ig::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.59f, 0.99f, 0.87f, 1.f});
    ig::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.27f, 0.72f, 0.65f, 1.f});
    ig::PushStyleColor(ImGuiCol_Text, panel);
    const bool submit = ig::Button("Apply", {-1.f, 0});
    ig::PopStyleColor(4);
    ig::EndDisabled();
    if (submit && apply) {
        desired = editor.observed = editor.normalized = editor.draft;
        // The action may disable its own button. Don't strand keyboard focus on it.
        state.focusFirst = ig::GetIO().NavVisible;
        return true;
    }
    return false;
}

void pageScroll() {
    if (ig::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) || !ig::GetScrollMaxY()) return;
    const float page = ig::GetWindowHeight() - 2.f * ig::GetTextLineHeightWithSpacing();
    if (ig::IsKeyPressed(ImGuiKey_PageDown)) ig::SetScrollY(ig::GetScrollY() + page);
    if (ig::IsKeyPressed(ImGuiKey_PageUp)) ig::SetScrollY(ig::GetScrollY() - page);
}

void feature(const char* name, bool available, int result, bool ready) {
    ig::TableNextRow();
    ig::TableNextColumn();
    ig::TextWrapped("%s", name);
    ig::TableNextColumn();
    ig::TextColored(available ? accent : quiet, "%s", available ? "Supported" :
                    !ready && result == -1 ? "Unknown" : "Unavailable");
    ig::TableNextColumn();
    if (result == -1) ig::TextDisabled("--");
    else ig::Text("%d", result);
}

void diagnostics(const Capabilities& c, const Status& s, const ActivityMonitor& activity, RenderInfo render) {
    if (ig::BeginChild("##diagnostics")) {
        ig::Spacing();
        viewport(render);
        measured(s, activity);
        error(s, true);
        if (ig::BeginTable("##caps", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ig::TableSetupColumn("Feature", 0, 1.65f);
            ig::TableSetupColumn("GPU support", 0, 1.1f);
            ig::TableSetupColumn("Result", 0, 0.65f);
            ig::TableHeadersRow();
            feature("DLSS / DLAA", c.dlss, c.dlssResult, s.ready);
            feature("Reflex", c.reflex, c.reflexResult, s.ready);
            feature("Latency markers", c.pcl, c.pclResult, s.ready);
            feature("Frame generation", c.fg && c.maxMultiplier >= 2, c.fgResult, s.ready);
            feature("Multi Frame Generation", c.fg && c.maxMultiplier >= 3, -1, s.ready);
            feature("Dynamic MFG", c.fg && c.dynamicMFG, -1, s.ready);
            ig::EndTable();
        }
        ig::Spacing();
        ig::TextColored(accent, "Frame generation");
        ig::TextWrapped("Proxy %s   /   FG %s   /   Window %s", s.proxy ? "connected" : "pending",
                        s.fgBound ? "connected" : "pending", activity.previous.foreground ? "active" : "inactive");
        if (c.fg && c.maxMultiplier >= 2)
            ig::TextWrapped("Maximum %ux   /   %s", c.maxMultiplier,
                            canGenerate(c, s, render) ? "Available for this output" : "Unavailable for this output");
        if (c.minDimension) ig::TextWrapped("Minimum output side    %u px", c.minDimension);
        ig::Text("FG status    0x%08X", s.fgStatus);
        if (s.fgStatus & 1u) note("Output resolution is too low.", amber);
        if (s.fgStatus & 2u) note("Reflex is inactive.", amber);
        if (s.fgStatus & 4u) note("The current HDR format is unsupported.", amber);
        if (s.fgStatus & 8u) note("Camera data is invalid.", amber);
        if (s.fgStatus & 16u) note("Back buffer index is unavailable.", amber);
        ig::Spacing();
        ig::TextColored(accent, "Session totals");
        if (s.applied.fpsLimit)
            ig::TextWrapped("Reflex limit%s    %u FPS", s.applied.dynamicMFG ? " / MFG target" : "",
                            s.applied.fpsLimit);
        else if (s.applied.dynamicMFG) ig::TextUnformatted("Automatic MFG target");
        ig::TextWrapped("DLSS / DLAA evaluations    %llu", static_cast<unsigned long long>(s.evaluations));
        ig::TextWrapped("Tagged frames    %llu", static_cast<unsigned long long>(s.framesTagged));
        ig::TextWrapped("SDK presents    %llu total    /    %u last update",
                        static_cast<unsigned long long>(s.totalPresented), s.presented);
        ig::TextWrapped("Extra frames presented    %llu", static_cast<unsigned long long>(s.generated));
        if (s.reportValid) {
            ig::Text("GPU active    %.2f ms", s.gpuActiveMs);
            ig::Text("Render latency    %.2f ms", s.renderLatencyMs);
        } else note("Waiting for a valid Reflex latency report.");
        note("Totals include earlier settings. Frame generation may pause in the background.");
        pageScroll();
    }
    ig::EndChild();
}
} // namespace

bool draw(nv::Settings& desired, const nv::Capabilities& caps, const nv::Status& status,
          float fps, bool& visible, RenderInfo render) {
    if (!visible || !ig::GetCurrentContext()) return false;
    return detail::drawMenu(desired, caps, status, fps, visible, {ig::GetTime(), 0, true}, render);
}

bool detail::drawMenu(Settings& desired, const Capabilities& caps, const Status& status,
                      float fps, bool& visible, MenuFrame frame, RenderInfo render) {
    if (!visible || !ig::GetCurrentContext()) return false;
    const auto* vp = ig::GetMainViewport();
    const float em = ig::GetFontSize();
    if (vp->WorkSize.x < 12.f * em || vp->WorkSize.y < 9.f * em) return false;
    static State state;
    if (state.context != ig::GetCurrentContext() || ig::GetFrameCount() <= state.lastFrame) {
        state = {};
        state.context = ig::GetCurrentContext();
    }
    const bool opened = state.lastFrame + 1 < ig::GetFrameCount() ||
                        state.activity.previous.opening != frame.opening;
    if (opened) {
        state.editor.initialized = false;
        state.activity = {};
        state.escapeForEdit = false;
        state.focusFirst = false;
        state.focusTab = ImGuiKey_None;
    }
    state.lastFrame = ig::GetFrameCount();
    state.editor.sync(desired, caps, status, render);
    state.activity.sample(status, frame);
    if (ig::IsKeyPressed(ImGuiKey_Escape, false) && !state.escapeForEdit) {
        visible = false;
        return false;
    }

    Theme theme(em);
    const ImVec2 available{vp->WorkSize.x - em, vp->WorkSize.y - em};
    const bool resized = vp->WorkSize.x != state.viewport.x || vp->WorkSize.y != state.viewport.y;
    state.viewport = vp->WorkSize;
    ig::SetNextWindowSizeConstraints({smaller(26.f * em, available.x), smaller(18.f * em, available.y)},
                                    available);
    ig::SetNextWindowSize({smaller(39.f * em, available.x), smaller(34.f * em, available.y)},
                          resized ? ImGuiCond_Always : ImGuiCond_FirstUseEver);
    ig::SetNextWindowPos(vp->GetWorkCenter(), resized ? ImGuiCond_Always : ImGuiCond_Appearing, {0.5f, 0.5f});
    if (opened) ig::SetNextWindowFocus(); // ImGui navigation only. Also dismiss a stale popup after F8.
    bool changed = false;
    if (ig::Begin("AbfRender    /    Graphics###abf-render", &visible,
                  ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ig::TextColored(status.ready ? accent : amber, "%s", status.ready ? "Streamline ready" : "Streamline offline");
        if (ig::GetWindowWidth() >= em * 24.f) {
            ig::SameLine();
            ig::TextDisabled(" F8 Close");
        }
        if (std::isfinite(fps) && fps > 0.f && ig::GetWindowWidth() >= em * 22.f) {
            char counter[32]{};
            std::snprintf(counter, sizeof(counter), "Render %.1f FPS", fps);
            const float x = ig::GetCursorPosX() + ig::GetContentRegionAvail().x - ig::CalcTextSize(counter).x;
            if (x > ig::GetItemRectMax().x - ig::GetWindowPos().x + ig::GetStyle().ItemSpacing.x) {
                ig::SameLine(x);
                ig::TextUnformatted(counter);
            }
        }
        if (ig::BeginTabBar("##abf-tabs", ImGuiTabBarFlags_DrawSelectedOverline)) {
            const auto shortcut = [](ImGuiKey key) {
                if (ig::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) || !ig::IsKeyPressed(key, false))
                    return ImGuiTabItemFlags_None;
                state.focusTab = key;
                return ImGuiTabItemFlags_SetSelected;
            };
            if (ig::BeginTabItem("F1 Graphics", nullptr, shortcut(ImGuiKey_F1))) {
                if (state.focusTab == ImGuiKey_F1) {
                    state.focusFirst = true;
                    state.focusTab = ImGuiKey_None;
                    ig::SetNavCursorVisible(true);
                }
                changed = settings(state, desired, caps, status, em, render);
                ig::EndTabItem();
            }
            if (ig::BeginTabItem("F3 Diagnostics", nullptr, shortcut(ImGuiKey_F3))) {
                if (state.focusTab == ImGuiKey_F3) state.focusTab = ImGuiKey_None;
                diagnostics(caps, status, state.activity, render);
                ig::EndTabItem();
            }
            ig::EndTabBar();
        }
    }
    ig::End();
    state.escapeForEdit = ig::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) || ig::GetIO().WantTextInput;
    return changed;
}
} // namespace abf::ui

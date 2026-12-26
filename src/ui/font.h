#pragma once
#include "imgui.h"
#include <windows.h>
#include <string>

namespace abf::ui::detail {
// The fallback menu is English. No game package, optional language pack or
// bundled system font is needed, including on a non-Korean Windows install.
inline ImFont* loadFont(ImFontAtlas& atlas, float pixels, bool systemFont = true) {
    ImFont* font = nullptr;
    wchar_t root[MAX_PATH]{};
    const auto n = systemFont ? GetWindowsDirectoryW(root, MAX_PATH) : 0u;
    if (n && n < MAX_PATH) {
        const auto file = std::wstring(root) + L"\\Fonts\\segoeui.ttf";
        char utf8[MAX_PATH * 4]{};
        if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES &&
            WideCharToMultiByte(CP_UTF8, 0, file.c_str(), -1, utf8, sizeof(utf8), nullptr, nullptr))
            font = atlas.AddFontFromFileTTF(utf8, pixels);
    }
    if (!font) {
        ImFontConfig cfg;
        cfg.SizePixels = pixels;
        font = atlas.AddFontDefault(&cfg);
    }
    return font && atlas.Build() ? font : nullptr;
}
} // namespace abf::ui::detail

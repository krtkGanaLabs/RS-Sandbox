#pragma once

// Drey: what the host (RedSquirrel's UI, APACE, a test) hands to the HTML cards.

#include <imgui.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace redsquirrel::drey
{
    // Fonts the host already loaded. Missing ones fall back to regular, regular to ImGui's current font.
    struct DreyFonts
    {
        ImFont* regular    = nullptr;
        ImFont* bold       = nullptr;
        ImFont* italic     = nullptr;
        ImFont* boldItalic = nullptr;
        ImFont* monospace  = nullptr;
    };

    // A picture the host turned into a texture (PNG, or an SVG it rasterised itself).
    struct DreyImage
    {
#ifdef IMGUI_HAS_TEXTURES
        ImTextureRef texture;               // a reference: a texture the host just registered draws once the backend uploads it
#else
        ImTextureID texture = ImTextureID{};
#endif
        float       width   = 0.0f;
        float       height  = 0.0f;
    };

    struct DreyHost
    {
        DreyFonts fonts;

        // Called once per allowed local file; the path is already checked by DreyPolicy.
        std::function<std::optional<DreyImage>(const std::filesystem::path& file)> loadImage;

        // A clicked link. Drey never follows links itself; the host decides
        // (open a RedSquirrel page, open a local file, or ignore).
        std::function<void(const std::string& url)> openLink;

        // The only folder cards may read images and style sheets from. Empty: nothing is loaded.
        std::filesystem::path resourceRoot;

        // 0 uses ImGui's current font size.
        float defaultFontSize = 0.0f;
    };
}

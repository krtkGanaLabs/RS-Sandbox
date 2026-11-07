#include "GUI_RedSquirrelFonts.h"

#include <array>
#include <cstdlib>
#include <filesystem>

#include "IconsFontAwesome7.h"
#include "RedSquirrelFontAwesomeSolid.h"
#include "RedSquirrelFontRoboto.h"

namespace redsquirrel
{
	namespace
	{
		ImFont* AddEmbedded(ImGuiIO& io, const unsigned char* data, unsigned int size, float pixels, bool merge,
			const ImWchar* glyphRanges = nullptr)
		{
			ImFontConfig config;
			config.FontDataOwnedByAtlas = false;   // the data lives in the executable
			config.MergeMode = merge;
			config.PixelSnapH = true;
			if (merge)
				config.GlyphMinAdvanceX = pixels;   // icons share one width, so they line up
			return io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(data), static_cast<int>(size),
				pixels, &config, glyphRanges);
		}

		ImFont* AddWithIcons(ImGuiIO& io, const unsigned char* data, unsigned int size, float pixels)
		{
			static const ImWchar iconRanges[] = { ICON_MIN_FA, ICON_MAX_16_FA, 0 };
			ImFont* font = AddEmbedded(io, data, size, pixels, false);
			AddEmbedded(io, RedSquirrelFontAwesomeSolid, RedSquirrelFontAwesomeSolidSize, pixels * 0.9f, true, iconRanges);
			return font;
		}

		ImFont* AddSystemMono(ImGuiIO& io, float pixels)
		{
			std::string windowsFolder;
#ifdef _WIN32
			char* variable = nullptr;
			size_t variableLength = 0;
			if (_dupenv_s(&variable, &variableLength, "WINDIR") == 0 && variable != nullptr)
				windowsFolder = variable;
			std::free(variable);
#else
			if (const char* variable = std::getenv("WINDIR"))
				windowsFolder = variable;
#endif
			if (windowsFolder.empty())
				return nullptr;
			const std::filesystem::path fonts = std::filesystem::path(windowsFolder) / "Fonts";
			for (const char* name : { "CascadiaMono.ttf", "CascadiaCode.ttf", "consola.ttf" })
			{
				std::error_code error;
				const std::filesystem::path candidate = fonts / name;
				if (std::filesystem::exists(candidate, error))
					return io.Fonts->AddFontFromFileTTF(candidate.string().c_str(), pixels);
			}
			return nullptr;
		}
	}

	RedSquirrelFonts LoadRedSquirrelFonts(ImGuiIO& io, float bodyPixels, float monoPixels)
	{
		RedSquirrelFonts fonts;
		fonts.body = AddWithIcons(io, RedSquirrelFontRoboto, RedSquirrelFontRobotoSize, bodyPixels);
		fonts.bold = fonts.body;
		fonts.mono = AddSystemMono(io, monoPixels);
		if (fonts.mono == nullptr)
			fonts.mono = fonts.body;
		return fonts;
	}
}

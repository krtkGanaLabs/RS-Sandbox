#pragma once

// Connects the theme to Dear ImGui. UI thread only.

#include <filesystem>
#include <string>
#include <vector>

#include "imgui.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	inline ImU32 ToU32(const Rgba& color)
	{
		return ImGui::ColorConvertFloat4ToU32(ImVec4(color.red, color.green, color.blue, color.alpha));
	}

	inline ImVec4 ToVec4(const Rgba& color) { return ImVec4(color.red, color.green, color.blue, color.alpha); }

	// Reads layer 1 from the host's current style.
	HostColors ReadHost(const ImGuiStyle& style, bool useHostAccent);

	class GUI_RedSquirrelThemeRuntime
	{
	public:
		// `overridesFile` may not exist; that simply means "no overrides".
		explicit GUI_RedSquirrelThemeRuntime(std::filesystem::path overridesFile, bool useHostAccent = false);

		// Once per frame. Re-resolves only when the host style, font scale or ui.toml changed.
		void Refresh();

		const RedSquirrelTheme& Current() const { return theme; }
		ImU32 Color(Token token) const { return ToU32(theme.Get(token)); }
		const std::vector<std::string>& Problems() const { return problems; }

	private:
		size_t HostFingerprint() const;

		std::filesystem::path overridesPath;
		bool followHostAccent = false;
		std::filesystem::file_time_type overridesStamp{};
		size_t hostFingerprint = 0;
		bool isResolved = false;
		RedSquirrelTheme theme;
		std::vector<std::string> problems;
	};

	// Rounded rectangle with a horizontal gradient between two theme colours.
	void GradientRoundRect(ImDrawList* drawList, ImVec2 min, ImVec2 max, float rounding,
		ImU32 startColor, ImU32 endColor, ImU32 borderColor = 0, float borderThickness = 1.0f);

	// 1.0 when idle or with reduced motion; breathes between 0.7 and 1.0 while busy.
	float PulseFactor(const Metrics& metrics, bool busy, double timeSeconds);

	// The colour mixed toward `surface` by the pulse factor.
	ImU32 Pulsed(const Rgba& color, const Rgba& surface, float factor);
}

#pragma once

// The bridge between the pure theme (Theme.h) and Dear ImGui. UI thread only:
// ImGui itself is single-threaded, and the resolved theme is owned here.

#include <filesystem>
#include <string>
#include <vector>

#include "imgui.h"
#include "Theme.h"

namespace rs::theme
{
	inline ImU32 ToU32(const Rgba& color)
	{
		return ImGui::ColorConvertFloat4ToU32(ImVec4(color.red, color.green, color.blue, color.alpha));
	}

	inline ImVec4 ToVec4(const Rgba& color) { return ImVec4(color.red, color.green, color.blue, color.alpha); }

	// Reads layer 1 from the host's current style.
	HostColors ReadHost(const ImGuiStyle& style, bool useHostAccent);

	class ThemeRuntime
	{
	public:
		// `overridesFile` may not exist; that simply means "no overrides".
		explicit ThemeRuntime(std::filesystem::path overridesFile, bool useHostAccent = false);

		// Call once per frame before drawing. Re-resolves only when the host style,
		// the font scale or the overrides file changed, so a host switching between
		// light and dark at runtime is picked up on the next frame.
		void Refresh();

		const Theme& Current() const { return theme_; }
		ImU32 Color(Token token) const { return ToU32(theme_.Get(token)); }
		const std::vector<std::string>& Problems() const { return problems_; }

	private:
		size_t HostFingerprint() const;

		std::filesystem::path overridesFile_;
		bool useHostAccent_ = false;
		std::filesystem::file_time_type overridesStamp_{};
		size_t hostFingerprint_ = 0;
		bool resolved_ = false;
		Theme theme_;
		std::vector<std::string> problems_;
	};

	// One rounded rectangle with a horizontal gradient (spec section 5). Colours are
	// solid theme mixes, so the result is identical on every surface and machine.
	void GradientRoundRect(ImDrawList* drawList, ImVec2 min, ImVec2 max, float rounding,
		ImU32 startColor, ImU32 endColor, ImU32 borderColor = 0, float borderThickness = 1.0f);

	// 1.0 when idle or with reduced motion; breathes between 0.7 and 1.0 while busy.
	float PulseFactor(const Metrics& metrics, bool busy, double timeSeconds);

	// Scales a colour's RGB toward `surface` by the pulse factor (keeps it a solid colour).
	ImU32 Pulsed(const Rgba& color, const Rgba& surface, float factor);
}

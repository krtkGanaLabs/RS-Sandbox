#include "GUI_RedSquirrelThemeRuntime.h"

#include <cmath>
#include <fstream>
#include <functional>
#include <sstream>

#include "imgui_internal.h"   // ShadeVertsLinearColorGradientKeepAlpha
#include "RedSquirrelUiBackground.h"

namespace redsquirrel
{
	namespace
	{
		Rgba FromVec4(const ImVec4& value) { return Rgba{ value.x, value.y, value.z, value.w }; }

		// The global font scale moved from ImGuiIO to ImGuiStyle in ImGui 1.92.
		float FontScale()
		{
#if IMGUI_VERSION_NUM >= 19200
			const ImGuiStyle& style = ImGui::GetStyle();
			return (style.FontScaleMain * style.FontScaleDpi);
#else
			return ImGui::GetIO().FontGlobalScale;
#endif
		}

		void HashCombine(size_t& seed, float value)
		{
			seed ^= std::hash<float>{}(value) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
		}
	}

	HostColors ReadHost(const ImGuiStyle& style, bool useHostAccent)
	{
		HostColors host;
		host.windowBackground = FromVec4(style.Colors[ImGuiCol_WindowBg]);
		host.windowBackground.alpha = 1.0f;   // surfaces are opaque; tints are mixes
		host.text = FromVec4(style.Colors[ImGuiCol_Text]);
		host.border = FromVec4(style.Colors[ImGuiCol_Border]);
		host.accent = FromVec4(style.Colors[ImGuiCol_CheckMark]);
		host.hasAccent = useHostAccent;
		return host;
	}

	GUI_RedSquirrelThemeRuntime::GUI_RedSquirrelThemeRuntime(std::filesystem::path overridesFile, bool useHostAccent)
		: overridesPath(std::move(overridesFile)), followHostAccent(useHostAccent)
	{
	}

	size_t GUI_RedSquirrelThemeRuntime::HostFingerprint() const
	{
		const ImGuiStyle& style = ImGui::GetStyle();
		size_t seed = 0;
		for (ImGuiCol column : { ImGuiCol_WindowBg, ImGuiCol_Text, ImGuiCol_Border, ImGuiCol_CheckMark })
		{
			const ImVec4& value = style.Colors[column];
			HashCombine(seed, value.x);
			HashCombine(seed, value.y);
			HashCombine(seed, value.z);
		}
		HashCombine(seed, FontScale());
		return seed;
	}

	std::filesystem::file_time_type GUI_RedSquirrelThemeRuntime::StampOf(const std::filesystem::path& file, bool& exists)
	{
		std::error_code error;
		exists = std::filesystem::exists(file, error);
		return (exists ? std::filesystem::last_write_time(file, error) : std::filesystem::file_time_type{});
	}

	void GUI_RedSquirrelThemeRuntime::AskOverridesProbe()
	{
		if (probe->asking.exchange(true))
			return;   // the last question is still on its way
		UiBackground::Instance().Post([answer = probe, file = overridesPath]
		{
			bool exists = false;
			const auto stamp = StampOf(file, exists);
			answer->stampTicks.store(static_cast<long long>(stamp.time_since_epoch().count()));
			answer->exists.store(exists);
			answer->asking.store(false);
		});
	}

	void GUI_RedSquirrelThemeRuntime::Refresh()
	{
		// The first call looks for itself (nothing is drawn before the theme is resolved); after that the disk is asked
		// off the UI thread, once a second, and a change in the ui.toml shows within about a second.
		bool hasOverrides = false;
		std::filesystem::file_time_type stamp{};
		if (!isResolved)
		{
			stamp = StampOf(overridesPath, hasOverrides);
			probe->exists.store(hasOverrides);
			probe->stampTicks.store(static_cast<long long>(stamp.time_since_epoch().count()));
			probedAt = ImGui::GetTime();
		}
		else
		{
			if (ImGui::GetTime() - probedAt >= 1.0)
			{
				probedAt = ImGui::GetTime();
				AskOverridesProbe();
			}
			hasOverrides = probe->exists.load();
			stamp = std::filesystem::file_time_type(std::filesystem::file_time_type::duration(probe->stampTicks.load()));
		}
		const size_t fingerprint = HostFingerprint();
		if (isResolved && fingerprint == hostFingerprint && stamp == overridesStamp)
			return;

		problems.clear();
		Overrides overrides;
		if (hasOverrides)
		{
			std::ifstream file(overridesPath);
			std::stringstream text;
			text << file.rdbuf();
			overrides = Overrides::Parse(text.str(), &problems);
			if (const auto found = overrides.values.find("follow_host_accent"); found != overrides.values.end())
				followHostAccent = (found->second == "true" || found->second == "1");
		}
		if (overrides.values.find("look") == overrides.values.end())
			overrides.values["look"] = "crisp";   // the crisp look is the default for now; look = classic in ui.toml goes back
		theme = Resolve(ReadHost(ImGui::GetStyle(), followHostAccent), overrides, FontScale(), &problems);
		hostFingerprint = fingerprint;
		overridesStamp = stamp;
		isResolved = true;
	}

	void GradientRoundRect(ImDrawList* drawList, ImVec2 min, ImVec2 max, float rounding,
		ImU32 startColor, ImU32 endColor, ImU32 borderColor, float borderThickness)
	{
		const int firstVertex = drawList->VtxBuffer.Size;
		drawList->AddRectFilled(min, max, IM_COL32_WHITE, rounding);
		const int lastVertex = drawList->VtxBuffer.Size;
		ImGui::ShadeVertsLinearColorGradientKeepAlpha(drawList, firstVertex, lastVertex,
			min, ImVec2(max.x, min.y), startColor, endColor);
		if (borderColor != 0)
			drawList->AddRect(min, max, borderColor, rounding, borderThickness);
	}

	float PulseFactor(const Metrics& metrics, bool busy, double timeSeconds)
	{
		if (!busy || metrics.reduceMotion || metrics.pulseSeconds <= 0.0f)
			return 1.0f;
		const double phase = std::fmod(timeSeconds, static_cast<double>(metrics.pulseSeconds))
			/ metrics.pulseSeconds;
		return (0.85f + 0.15f * static_cast<float>(std::cos(phase * 6.283185307179586)));
	}

	ImU32 Pulsed(const Rgba& color, const Rgba& surface, float factor)
	{
		return ToU32(Mix(surface, color, factor));
	}
}

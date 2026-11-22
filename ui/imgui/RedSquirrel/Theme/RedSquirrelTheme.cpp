#include "RedSquirrelTheme.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace redsquirrel
{
	namespace
	{
		constexpr std::array<std::string_view, static_cast<size_t>(Token::Count)> TokenNames{
			"surface0", "surface1", "surface2", "border",
			"text", "text_secondary", "text_muted",
			"accent", "success", "warning", "error", "info",
			"user_tint_start", "user_tint_end", "model_tint_start", "model_tint_end",
			"card_start", "card_end",
			"diff_add", "diff_remove", "diff_add_strong", "diff_remove_strong",
			"syn_keyword", "syn_type", "syn_string", "syn_comment", "syn_number", "syn_function",
			"squirrel_body", "squirrel_tail", "squirrel_shade", "squirrel_muzzle", "squirrel_outline",
		};

		constexpr std::array<std::string_view, static_cast<size_t>(Phase::Count)> PhaseNames{
			"thinking", "planning", "building", "review", "done", "failed",
		};

		struct HueSpec
		{
			float hue;
			float darkLightness;
			float lightLightness;
		};

		// Phases and states keep their hue in both themes; only lightness flips.
		constexpr std::array<HueSpec, 5> PhaseHues{ {
			{ 270.0f, 0.72f, 0.45f }, { 215.0f, 0.70f, 0.42f }, { 35.0f, 0.68f, 0.40f },
			{ 175.0f, 0.66f, 0.36f }, { 140.0f, 0.64f, 0.34f } } };
		constexpr HueSpec SuccessHue{ 140.0f, 0.62f, 0.34f };
		constexpr HueSpec WarningHue{ 38.0f, 0.62f, 0.40f };
		constexpr HueSpec ErrorHue{ 0.0f, 0.66f, 0.44f };
		constexpr HueSpec InfoHue{ 205.0f, 0.66f, 0.40f };
		constexpr float StateSaturation = 0.65f;

		constexpr const char* DefaultAccent = "#D2552B";   // red-squirrel copper (light theme; readable on white)

		// The dark palette of the design mockups (U01 to U17): ground, card, raised control, line, three text levels,
		// the copper accent and the four state colours.
		// Tonal elevation of the dark theme: how much lighter, and how much of the accent, each step up gets.
		constexpr float ElevationTintCard = 0.03f;
		constexpr float ElevationLiftRaised = 0.012f;
		constexpr float ElevationTintRaised = 0.05f;
		constexpr float ElevationLiftBorder = 0.035f;
		constexpr float ElevationTintBorder = 0.07f;
		constexpr const char* MockSurface0 = "#0F0F10";
		constexpr const char* MockSurface1 = "#17171A";
		constexpr const char* MockSurface2 = "#1D1D21";
		constexpr const char* MockBorder = "#2C2C31";
		constexpr const char* MockText = "#ECECEE";
		constexpr const char* MockTextSecondary = "#A9A9B1";
		constexpr const char* MockTextMuted = "#8B8B93";
		constexpr const char* MockAccent = "#E0763A";
		constexpr const char* MockSuccess = "#3FB37F";
		constexpr const char* MockWarning = "#F0A23C";
		constexpr const char* MockError = "#E5534B";
		constexpr const char* MockInfo = "#4C9AFF";

		// The crisp look's dark palette: a cooler ground, a wider step between ground, card and control, a hairline
		// that only just shows, and the same copper a little brighter. Light hosts keep the derived colours.
		constexpr const char* CrispSurface0 = "#0D0F13";
		constexpr const char* CrispSurface1 = "#14171C";
		constexpr const char* CrispSurface2 = "#1C2027";
		constexpr const char* CrispBorder = "#262B35";
		constexpr const char* CrispText = "#E8EAEE";
		constexpr const char* CrispTextSecondary = "#B4BCC8";
		constexpr const char* CrispTextMuted = "#9AA3B2";
		constexpr const char* CrispAccent = "#E8703A";
		constexpr const char* CrispSuccess = "#4CC38A";
		constexpr const char* CrispWarning = "#F0B24A";
		constexpr const char* CrispError = "#F0655C";
		constexpr const char* CrispInfo = "#5B8DEF";

		Rgba FromSpec(const HueSpec& spec, bool dark, float saturation = StateSaturation)
		{
			return FromHsl({ spec.hue, saturation, dark ? spec.darkLightness : spec.lightLightness });
		}

		Rgba Hex(const char* text)
		{
			Rgba color;
			ParseHex(text, color);
			return color;
		}

		std::string_view Trim(std::string_view text)
		{
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
				text.remove_prefix(1);
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
				text.remove_suffix(1);
			return text;
		}

		void Report(std::vector<std::string>* problems, std::string message)
		{
			if (problems != nullptr)
				problems->push_back(std::move(message));
		}

		// The value of `scale` in ui.toml: true and the number when it is one within the range.
		bool ReadScale(const std::string& text, float& scale)
		{
			char* end = nullptr;
			const float value = std::strtof(text.c_str(), &end);
			if (end == text.c_str() || *end != '\0' || !(value >= kSmallestScale && value <= kLargestScale))
				return false;
			scale = value;
			return true;
		}

		bool ParseNumber(const std::string& text, float& out)
		{
			char* end = nullptr;
			const float value = std::strtof(text.c_str(), &end);
			if (end == text.c_str() || *end != '\0')
				return false;
			out = value;
			return true;
		}
	}

	std::string_view TokenName(Token token) { return TokenNames[static_cast<size_t>(token)]; }
	std::string_view PhaseName(Phase phase) { return PhaseNames[static_cast<size_t>(phase)]; }

	float MotionBlend(float deltaSeconds, float seconds)
	{
		if (seconds <= 0.0f)
			return 1.0f;
		if (deltaSeconds <= 0.0f)
			return 0.0f;
		// 4.6 time constants: e^-4.6 is 1%, so the value is about 99% of the way after `seconds`.
		return (1.0f - std::exp(-4.6f * deltaSeconds / seconds));
	}

	float Metrics::Space(int level) const
	{
		const int index = std::clamp(level, 1, static_cast<int>(spacing.size())) - 1;
		return (spacing[static_cast<size_t>(index)] * scale);
	}

	Overrides Overrides::Parse(std::string_view text, std::vector<std::string>* problems)
	{
		Overrides result;
		int lineNumber = 0;
		while (!text.empty())
		{
			++lineNumber;
			const size_t lineEnd = text.find('\n');
			std::string_view line = Trim(text.substr(0, lineEnd));
			text = (lineEnd == std::string_view::npos) ? std::string_view{} : text.substr(lineEnd + 1);
			if (line.empty() || line.front() == '#' || line.front() == '[')
				continue;   // comment or section header
			const size_t equals = line.find('=');
			if (equals == std::string_view::npos)
			{
				Report(problems, "ui.toml line " + std::to_string(lineNumber) + ": expected key = value");
				continue;
			}
			std::string_view value = Trim(line.substr(equals + 1));
			if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
				value = value.substr(1, value.size() - 2);
			result.values[std::string(Trim(line.substr(0, equals)))] = std::string(value);
		}
		return result;
	}

	std::string Overrides::Update(std::string_view existing, const std::map<std::string, std::string, std::less<>>& changes)
	{
		std::string result;
		std::map<std::string, std::string, std::less<>> pending = changes;
		while (!existing.empty())
		{
			const size_t lineEnd = existing.find('\n');
			const std::string_view line = existing.substr(0, lineEnd);
			existing = (lineEnd == std::string_view::npos) ? std::string_view{} : existing.substr(lineEnd + 1);
			const std::string_view trimmed = Trim(line);
			const size_t equals = trimmed.find('=');
			if (equals != std::string_view::npos && trimmed.front() != '#')
			{
				const auto found = pending.find(Trim(trimmed.substr(0, equals)));
				if (found != pending.end())
				{
					result += found->first + " = " + found->second + "\n";
					pending.erase(found);
					continue;
				}
			}
			result += std::string(line) + "\n";
		}
		for (const auto& [key, value] : pending)
			result += key + " = " + value + "\n";
		return result;
	}

	RedSquirrelTheme Resolve(const HostColors& host, const Overrides& overrides, float scale,
		std::vector<std::string>* problems)
	{
		RedSquirrelTheme theme;
		theme.metrics.scale = scale;
		const bool dark = IsDark(host.windowBackground);
		theme.dark = dark;
		if (const auto found = overrides.values.find("look"); found != overrides.values.end())
		{
			if (found->second == "crisp")
				theme.look = Look::Crisp;
			else if (found->second != "classic")
				Report(problems, "ui.toml: look is classic or crisp");
		}
		const bool crisp = theme.Crisp();
		auto& c = theme.colors;
		auto set = [&c](Token token, const Rgba& color) { c[static_cast<size_t>(token)] = color; };
		auto get = [&c](Token token) { return c[static_cast<size_t>(token)]; };

		// Surfaces: same hue as the host background, one and two steps "up".
		const Rgba surface0 = dark ? Hex(crisp ? CrispSurface0 : MockSurface0) : host.windowBackground;
		set(Token::Surface0, surface0);
		set(Token::Surface1, Elevate(surface0, dark, 0.04f));
		set(Token::Surface2, Elevate(surface0, dark, 0.08f));
		set(Token::Border, Mix(surface0, host.border, 0.6f));

		// Text levels, each guaranteed readable on the raised surface.
		const Rgba hostText = EnsureContrast(host.text, get(Token::Surface2), MinimumTextContrast);
		set(Token::Text, hostText);
		set(Token::TextSecondary, EnsureContrast(Mix(surface0, hostText, 0.72f), get(Token::Surface1), MinimumTextContrast));
		set(Token::TextMuted, EnsureContrast(Mix(surface0, hostText, 0.50f), get(Token::Surface1), 3.0f));
		if (dark)
		{   // the mockups' own greys, still checked for contrast
			set(Token::Surface0, Hex(MockSurface0));
			set(Token::Surface1, Hex(MockSurface1));
			set(Token::Surface2, Hex(MockSurface2));
			set(Token::Border, Hex(MockBorder));
			set(Token::Text, EnsureContrast(Hex(MockText), get(Token::Surface2), MinimumTextContrast));
			set(Token::TextSecondary, EnsureContrast(Hex(MockTextSecondary), get(Token::Surface1), MinimumTextContrast));
			set(Token::TextMuted, EnsureContrast(Hex(MockTextMuted), get(Token::Surface1), 3.0f));
		}
		if (dark && crisp)
		{   // the crisp palette, checked for contrast the same way; the muted text passes 4.5 here, not only 3
			set(Token::Surface0, Hex(CrispSurface0));
			set(Token::Surface1, Hex(CrispSurface1));
			set(Token::Surface2, Hex(CrispSurface2));
			set(Token::Border, Hex(CrispBorder));
			set(Token::Text, EnsureContrast(Hex(CrispText), get(Token::Surface2), MinimumTextContrast));
			set(Token::TextSecondary, EnsureContrast(Hex(CrispTextSecondary), get(Token::Surface2), MinimumTextContrast));
			set(Token::TextMuted, EnsureContrast(Hex(CrispTextMuted), get(Token::Surface2), MinimumTextContrast));
		}

		const Rgba accent = host.hasAccent ? host.accent : Hex(dark ? (crisp ? CrispAccent : MockAccent) : DefaultAccent);
		set(Token::Accent, accent);
		if (dark)
		{
			// Depth on a dark ground is shown by lightness, not by shadow: what is nearer to the person is a little lighter
			// and carries a little of the accent. The ground stays as it is; the steps and the line between panes move.
			set(Token::Surface1, Mix(get(Token::Surface1), accent, ElevationTintCard));
			set(Token::Surface2, Mix(Elevate(get(Token::Surface2), true, ElevationLiftRaised), accent, ElevationTintRaised));
			set(Token::Border, Mix(Elevate(get(Token::Border), true, ElevationLiftBorder), accent, ElevationTintBorder));
			const Token lightest = crisp ? Token::Surface2 : Token::Surface1;
			set(Token::Text, EnsureContrast(get(Token::Text), get(Token::Surface2), MinimumTextContrast));
			set(Token::TextSecondary, EnsureContrast(get(Token::TextSecondary), get(lightest), MinimumTextContrast));
			set(Token::TextMuted, EnsureContrast(get(Token::TextMuted), get(lightest), crisp ? MinimumTextContrast : 3.0f));
		}
		set(Token::Success, dark ? Hex(MockSuccess) : FromSpec(SuccessHue, dark));
		set(Token::Warning, dark ? Hex(MockWarning) : FromSpec(WarningHue, dark));
		set(Token::Error, dark ? Hex(MockError) : FromSpec(ErrorHue, dark));
		set(Token::Info, dark ? Hex(MockInfo) : FromSpec(InfoHue, dark));
		if (dark && crisp)
		{
			set(Token::Success, Hex(CrispSuccess));
			set(Token::Warning, Hex(CrispWarning));
			set(Token::Error, Hex(CrispError));
			set(Token::Info, Hex(CrispInfo));
		}

		// Tints are solid mixes against the surface they sit on (spec section 5).
		set(Token::UserTintStart, Mix(surface0, accent, 0.18f));
		set(Token::UserTintEnd, Mix(surface0, accent, 0.06f));
		set(Token::ModelTintStart, Mix(surface0, hostText, 0.06f));
		set(Token::ModelTintEnd, Mix(surface0, hostText, 0.02f));
		set(Token::CardStart, Mix(surface0, get(Token::Surface2), 0.80f));
		set(Token::CardEnd, Mix(surface0, get(Token::Surface2), 0.50f));

		set(Token::DiffAdd, Mix(surface0, get(Token::Success), 0.18f));
		set(Token::DiffRemove, Mix(surface0, get(Token::Error), 0.18f));
		set(Token::DiffAddStrong, Mix(surface0, get(Token::Success), 0.40f));
		set(Token::DiffRemoveStrong, Mix(surface0, get(Token::Error), 0.40f));

		const Rgba codeSurface = get(Token::Surface2);
		auto syntax = [&](float hue, float saturation) {
			return EnsureContrast(FromSpec({ hue, 0.70f, 0.38f }, dark, saturation), codeSurface, MinimumTextContrast);
		};
		set(Token::SynKeyword, syntax(280.0f, 0.55f));
		set(Token::SynType, syntax(190.0f, 0.55f));
		set(Token::SynString, syntax(30.0f, 0.60f));
		set(Token::SynComment, EnsureContrast(get(Token::TextMuted), codeSurface, 3.0f));
		set(Token::SynNumber, syntax(150.0f, 0.50f));
		set(Token::SynFunction, syntax(50.0f, 0.60f));

		set(Token::SquirrelBody, Hex("#B8321E"));
		set(Token::SquirrelTail, Hex("#E8792B"));
		set(Token::SquirrelShade, Hex("#7A1F12"));
		set(Token::SquirrelMuzzle, Hex("#F3D9C4"));
		set(Token::SquirrelOutline, dark ? Rgba{ 1, 1, 1, 1 } : Rgba{ 0, 0, 0, 1 });

		// Layer 3: overrides, by token name.
		for (size_t index = 0; index < c.size(); ++index)
		{
			const auto found = overrides.values.find(TokenNames[index]);
			if (found == overrides.values.end())
				continue;
			Rgba color;
			if (ParseHex(found->second, color))
				c[index] = color;
			else
				Report(problems, "ui.toml: " + found->first + " is not a #RRGGBB colour");
		}

		// Phase pills, derived after overrides so an overridden surface is respected.
		const Rgba pillSurface = get(Token::Surface0);
		for (size_t index = 0; index < PhaseHues.size(); ++index)
		{
			const Rgba phaseColor = EnsureContrast(FromSpec(PhaseHues[index], dark), pillSurface, MinimumTextContrast);
			theme.phases[index] = { Mix(pillSurface, phaseColor, 0.22f), Mix(pillSurface, phaseColor, 0.06f),
				Mix(pillSurface, phaseColor, 0.35f), phaseColor };
		}
		const Rgba failed = EnsureContrast(get(Token::Error), pillSurface, MinimumTextContrast);
		theme.phases[static_cast<size_t>(Phase::Failed)] = { Mix(pillSurface, failed, 0.22f),
			Mix(pillSurface, failed, 0.06f), Mix(pillSurface, failed, 0.35f), failed };

		// Metric overrides.
		auto metric = [&](const char* key, float& target) {
			const auto found = overrides.values.find(key);
			if (found != overrides.values.end() && !ParseNumber(found->second, target))
				Report(problems, std::string("ui.toml: ") + key + " is not a number");
		};
		metric("radius_small", theme.metrics.radiusSmall);
		metric("radius_medium", theme.metrics.radiusMedium);
		metric("radius_large", theme.metrics.radiusLarge);
		metric("font_body", theme.metrics.fontBody);
		metric("font_display", theme.metrics.fontDisplay);
		metric("font_title", theme.metrics.fontTitle);
		metric("font_section", theme.metrics.fontSection);
		metric("font_caption", theme.metrics.fontSmall);
		metric("font_code", theme.metrics.fontMono);
		metric("pulse_seconds", theme.metrics.pulseSeconds);
		metric("motion_fast", theme.metrics.motionFast);
		metric("motion_slow", theme.metrics.motionSlow);
		metric("motion_page", theme.metrics.motionPage);
		metric("motion_card", theme.metrics.motionCard);
		metric("motion_stagger", theme.metrics.motionStagger);
		metric("motion_strength", theme.metrics.motionStrength);
		if (const auto found = overrides.values.find("reduce_motion"); found != overrides.values.end())
			theme.metrics.reduceMotion = (found->second == "true" || found->second == "1");
		// scale: used once, at start, by the app (StartScale); here only checked, so a wrong value is reported.
		if (const auto found = overrides.values.find("scale"); found != overrides.values.end())
		{
			float ignored = 1.0f;
			if (!ReadScale(found->second, ignored))
				Report(problems, "ui.toml: scale is a number from 0.5 to 3, not " + found->second);
		}
		// motion = off: the same switch under a plainer name (the test runs set it). It only ever switches motion off.
		if (const auto found = overrides.values.find("motion"); found != overrides.values.end())
		{
			if (found->second == "off")
				theme.metrics.reduceMotion = true;
			else if (found->second != "on")
				Report(problems, "ui.toml: motion is on or off, not " + found->second);
		}

		for (const auto& [key, value] : overrides.values)
		{
			const bool knownColor = std::find(TokenNames.begin(), TokenNames.end(), key) != TokenNames.end();
			const bool knownMetric = key == "radius_small" || key == "radius_medium" || key == "radius_large"
				|| key == "font_body" || key == "font_display" || key == "font_title" || key == "font_section" || key == "font_caption" || key == "font_code"
				|| key == "pulse_seconds" || key == "reduce_motion" || key == "motion_fast" || key == "motion_slow"
				|| key == "motion_page" || key == "motion_card" || key == "motion_stagger" || key == "motion_strength" || key == "look" || key == "motion" || key == "scale"
				|| key == "show_mascot" || key == "follow_host_accent";
			if (!knownColor && !knownMetric)
				Report(problems, "ui.toml: unknown key " + key);
		}
		return theme;
	}

	float StartScale(const Overrides& overrides, float detected, std::vector<std::string>* problems)
	{
		float scale = 1.0f;
		if (const auto found = overrides.values.find("scale"); found != overrides.values.end())
		{
			if (ReadScale(found->second, scale))
				return scale;
			Report(problems, "ui.toml: scale is a number from 0.5 to 3, not " + found->second);
		}
		if (!(detected > 0.0f))   // nothing detected (or not a number): as designed
			return 1.0f;
		return std::clamp(detected, kSmallestScale, kLargestScale);
	}
}

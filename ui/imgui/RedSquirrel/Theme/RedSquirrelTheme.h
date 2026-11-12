#pragma once

// Theme tokens: host colours -> derived values -> ui.toml overrides.
// See docs/design/RedSquirrel_UiSpec.md. Widgets use tokens, never literal colours or sizes.

#include <array>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelColor.h"

namespace redsquirrel
{
	enum class Token
	{
		Surface0, Surface1, Surface2, Border,
		Text, TextSecondary, TextMuted,
		Accent, Success, Warning, Error, Info,
		UserTintStart, UserTintEnd, ModelTintStart, ModelTintEnd,
		CardStart, CardEnd,
		DiffAdd, DiffRemove, DiffAddStrong, DiffRemoveStrong,
		SynKeyword, SynType, SynString, SynComment, SynNumber, SynFunction,
		SquirrelBody, SquirrelTail, SquirrelShade, SquirrelMuzzle, SquirrelOutline,
		Count
	};

	enum class Phase { Thinking, Planning, Building, Review, Done, Failed, Count };

	// Name used in ui.toml, e.g. "surface1", "diff_add_strong".
	std::string_view TokenName(Token token);
	std::string_view PhaseName(Phase phase);

	struct HostColors
	{
		Rgba windowBackground;
		Rgba text;
		Rgba border;
		Rgba accent;
		bool hasAccent = false;   // false: use the RedSquirrel default accent
	};

	struct PillColors
	{
		Rgba fillStart;
		Rgba fillEnd;
		Rgba border;
		Rgba text;
	};

	struct Metrics
	{
		float scale = 1.0f;                                   // host DPI / font scale
		std::array<float, 6> spacing{ 4, 8, 12, 16, 24, 32 }; // S1..S6
		float radiusSmall = 6.0f;
		float radiusMedium = 10.0f;
		float radiusLarge = 12.0f;
		float radiusButton = 8.0f;   // buttons and segments; cards use radiusMedium (10), chips radiusLarge (12)
		// The one text size hierarchy, in pixels at scale 1: display (the large numbers of tiles), title (a page),
		// section (a card or section heading), body, caption (small muted lines, labels of tiny controls), code.
		float fontDisplay = 24.0f;
		float fontTitle = 20.0f;
		float fontSection = 15.0f;
		float fontBody = 14.0f;
		float fontSmall = 12.0f;   // the caption
		float fontMono = 13.0f;
		float pulseSeconds = 1.5f;
		bool reduceMotion = false;

		float Space(int level) const;        // 1..6, scaled
		float Scaled(float value) const { return (value * scale); }
	};

	struct RedSquirrelTheme
	{
		bool dark = true;
		std::array<Rgba, static_cast<size_t>(Token::Count)> colors{};
		std::array<PillColors, static_cast<size_t>(Phase::Count)> phases{};
		Metrics metrics;

		const Rgba& Get(Token token) const { return colors[static_cast<size_t>(token)]; }
		const PillColors& PhasePill(Phase phase) const { return phases[static_cast<size_t>(phase)]; }
	};

	// "key = value" pairs from ui.toml. Values are "#RRGGBB[AA]" for colours or
	// numbers for metrics. Unknown keys are reported, never fatal.
	struct Overrides
	{
		std::map<std::string, std::string, std::less<>> values;

		static Overrides Parse(std::string_view text, std::vector<std::string>* problems = nullptr);

		// `existing` with these keys set: lines for them are replaced in place, missing ones are
		// appended; comments and every other line stay as they were.
		static std::string Update(std::string_view existing, const std::map<std::string, std::string, std::less<>>& changes);
	};

	constexpr float MinimumTextContrast = 4.5f;   // WCAG AA

	RedSquirrelTheme Resolve(const HostColors& host, const Overrides& overrides = {}, float scale = 1.0f,
		std::vector<std::string>* problems = nullptr);
}

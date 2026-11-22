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

	// The look. Classic is the one the app has always had and stays the default. Crisp is a calmer one: one accent in
	// every place, flat cards, neutral selections and eased hover. Chosen with `look = crisp` in ui.toml. Widgets ask
	// the theme (Crisp()), never a setting, so a look changes in the shared widgets and nowhere else.
	enum class Look { Classic, Crisp };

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
		float motionFast = 0.12f;   // hover and press
		float motionSlow = 0.20f;   // something that appears or moves: a toast, a sliding selection
		// The arrivals (see GUI_RedSquirrelMotion.h). Whatever is set here, nothing takes longer than 0.25 s.
		float motionPage = 0.16f;      // the page after a change of place
		float motionCard = 0.16f;      // a card that arrives on a page already shown
		float motionStagger = 0.02f;   // between cards that arrive together
		float motionStrength = 0.6f;   // how much of a veil there is at its start: 0 none, 1 the content starts hidden
		bool reduceMotion = false;

		float Space(int level) const;        // 1..6, scaled
		float Scaled(float value) const { return (value * scale); }
	};

	struct RedSquirrelTheme
	{
		bool dark = true;
		Look look = Look::Classic;
		bool Crisp() const { return (look == Look::Crisp); }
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

	// How far an eased value moves towards its target in one frame of `deltaSeconds`, so that it is about 99% there
	// after `seconds`: 0 for no time passed, 1 for no duration. The same step at any frame rate.
	float MotionBlend(float deltaSeconds, float seconds);

	// The UI scale the app starts with: `scale` from ui.toml when it is a number from 0.5 to 3 (so a test run can
	// choose 1, 1.25 or 1.5 on any PC), otherwise `detected`, the monitor's own scale (its DPI / 96), held to the same
	// range. Read once at start: fonts, ImGui's style sizes and the theme's metrics all follow it.
	inline constexpr float kSmallestScale = 0.5f;
	inline constexpr float kLargestScale = 3.0f;
	float StartScale(const Overrides& overrides, float detected, std::vector<std::string>* problems = nullptr);

	RedSquirrelTheme Resolve(const HostColors& host, const Overrides& overrides = {}, float scale = 1.0f,
		std::vector<std::string>* problems = nullptr);
}

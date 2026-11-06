#pragma once

// Colour maths for the theme. No ImGui dependency, so it is unit-tested on its own.

#include <string_view>

namespace rs::theme
{
	struct Rgba
	{
		float red = 0.0f;
		float green = 0.0f;
		float blue = 0.0f;
		float alpha = 1.0f;
	};

	struct Hsl
	{
		float hueDegrees = 0.0f;
		float saturation = 0.0f;
		float lightness = 0.0f;
	};

	// WCAG relative luminance, 0 (black) .. 1 (white).
	float RelativeLuminance(const Rgba& color);

	// WCAG contrast ratio, 1 .. 21.
	float ContrastRatio(const Rgba& first, const Rgba& second);

	// Linear mix: ratio 0 gives `from`, ratio 1 gives `to`. Alpha is mixed too.
	Rgba Mix(const Rgba& from, const Rgba& to, float ratio);

	Hsl ToHsl(const Rgba& color);
	Rgba FromHsl(const Hsl& hsl, float alpha = 1.0f);

	// Moves `text` lightness away from `surface` until the contrast reaches
	// `minimumRatio` (or black/white is reached). Hue and saturation are kept.
	Rgba EnsureContrast(const Rgba& text, const Rgba& surface, float minimumRatio);

	// Lighter on a dark surface, darker on a light one, by `amount` (0..1 lightness).
	Rgba Elevate(const Rgba& surface, bool darkTheme, float amount);

	bool IsDark(const Rgba& background);

	// "#RRGGBB" or "#RRGGBBAA". Returns false and leaves `out` untouched on bad input.
	bool ParseHex(std::string_view text, Rgba& out);
}

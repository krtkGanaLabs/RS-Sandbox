#include "RedSquirrelColor.h"

#include <algorithm>
#include <cmath>

namespace redsquirrel
{
	namespace
	{
		float Linearize(float channel)
		{
			if (channel <= 0.04045f)
				return (channel / 12.92f);
			return std::pow((channel + 0.055f) / 1.055f, 2.4f);
		}

		float HueToChannel(float lowValue, float highValue, float hueFraction)
		{
			if (hueFraction < 0.0f)
				hueFraction += 1.0f;
			if (hueFraction > 1.0f)
				hueFraction -= 1.0f;
			if (hueFraction < 1.0f / 6.0f)
				return (lowValue + (highValue - lowValue) * 6.0f * hueFraction);
			if (hueFraction < 0.5f)
				return highValue;
			if (hueFraction < 2.0f / 3.0f)
				return (lowValue + (highValue - lowValue) * (2.0f / 3.0f - hueFraction) * 6.0f);
			return lowValue;
		}

		int HexDigit(char digit)
		{
			if (digit >= '0' && digit <= '9')
				return (digit - '0');
			if (digit >= 'a' && digit <= 'f')
				return (digit - 'a' + 10);
			if (digit >= 'A' && digit <= 'F')
				return (digit - 'A' + 10);
			return -1;
		}
	}

	float RelativeLuminance(const Rgba& color)
	{
		return (0.2126f * Linearize(color.red) + 0.7152f * Linearize(color.green)
			+ 0.0722f * Linearize(color.blue));
	}

	float ContrastRatio(const Rgba& first, const Rgba& second)
	{
		const float lighter = (std::max)(RelativeLuminance(first), RelativeLuminance(second));
		const float darker = (std::min)(RelativeLuminance(first), RelativeLuminance(second));
		return ((lighter + 0.05f) / (darker + 0.05f));
	}

	Rgba Mix(const Rgba& from, const Rgba& to, float ratio)
	{
		const float clamped = std::clamp(ratio, 0.0f, 1.0f);
		return Rgba{ from.red + (to.red - from.red) * clamped,
			from.green + (to.green - from.green) * clamped,
			from.blue + (to.blue - from.blue) * clamped,
			from.alpha + (to.alpha - from.alpha) * clamped };
	}

	Hsl ToHsl(const Rgba& color)
	{
		const float maximum = (std::max)({ color.red, color.green, color.blue });
		const float minimum = (std::min)({ color.red, color.green, color.blue });
		const float lightness = (maximum + minimum) / 2.0f;
		const float range = maximum - minimum;
		if (range < 1e-6f)
			return Hsl{ 0.0f, 0.0f, lightness };

		const float saturation = (lightness > 0.5f) ? range / (2.0f - maximum - minimum)
			: range / (maximum + minimum);
		float hue = 0.0f;
		if (maximum == color.red)
			hue = (color.green - color.blue) / range + (color.green < color.blue ? 6.0f : 0.0f);
		else if (maximum == color.green)
			hue = (color.blue - color.red) / range + 2.0f;
		else
			hue = (color.red - color.green) / range + 4.0f;
		return Hsl{ hue * 60.0f, saturation, lightness };
	}

	Rgba FromHsl(const Hsl& hsl, float alpha)
	{
		const float lightness = std::clamp(hsl.lightness, 0.0f, 1.0f);
		const float saturation = std::clamp(hsl.saturation, 0.0f, 1.0f);
		if (saturation < 1e-6f)
			return Rgba{ lightness, lightness, lightness, alpha };

		const float highValue = (lightness < 0.5f) ? lightness * (1.0f + saturation)
			: lightness + saturation - lightness * saturation;
		const float lowValue = 2.0f * lightness - highValue;
		const float hueFraction = std::fmod(hsl.hueDegrees, 360.0f) / 360.0f;
		return Rgba{ HueToChannel(lowValue, highValue, hueFraction + 1.0f / 3.0f),
			HueToChannel(lowValue, highValue, hueFraction),
			HueToChannel(lowValue, highValue, hueFraction - 1.0f / 3.0f), alpha };
	}

	Rgba EnsureContrast(const Rgba& text, const Rgba& surface, float minimumRatio)
	{
		if (ContrastRatio(text, surface) >= minimumRatio)
			return text;
		Hsl adjusted = ToHsl(text);
		const float step = IsDark(surface) ? 0.02f : -0.02f;
		for (int attempt = 0; attempt < 50; ++attempt)
		{
			adjusted.lightness = std::clamp(adjusted.lightness + step, 0.0f, 1.0f);
			const Rgba candidate = FromHsl(adjusted, text.alpha);
			if (ContrastRatio(candidate, surface) >= minimumRatio || adjusted.lightness <= 0.0f
				|| adjusted.lightness >= 1.0f)
				return candidate;
		}
		return FromHsl(adjusted, text.alpha);
	}

	Rgba Elevate(const Rgba& surface, bool darkTheme, float amount)
	{
		Hsl hsl = ToHsl(surface);
		hsl.lightness = std::clamp(hsl.lightness + (darkTheme ? amount : -amount), 0.0f, 1.0f);
		return FromHsl(hsl, surface.alpha);
	}

	bool IsDark(const Rgba& background)
	{
		return (RelativeLuminance(background) < 0.18f);  // ~ perceptual mid-grey
	}

	bool ParseHex(std::string_view text, Rgba& out)
	{
		if (text.size() != 7 && text.size() != 9)
			return false;
		if (text[0] != '#')
			return false;
		float channels[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		const size_t channelCount = (text.size() - 1) / 2;
		for (size_t index = 0; index < channelCount; ++index)
		{
			const int high = HexDigit(text[1 + index * 2]);
			const int low = HexDigit(text[2 + index * 2]);
			if (high < 0 || low < 0)
				return false;
			channels[index] = static_cast<float>(high * 16 + low) / 255.0f;
		}
		out = Rgba{ channels[0], channels[1], channels[2], channels[3] };
		return true;
	}
}

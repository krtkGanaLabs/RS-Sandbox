#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "RedSquirrelColor.h"
#include "RedSquirrelTheme.h"

using namespace redsquirrel;

namespace
{
	Rgba Hex(const char* text)
	{
		Rgba color;
		ParseHex(text, color);
		return color;
	}

	HostColors DarkHost() { return { Hex("#1E1F22"), Hex("#DCDCDC"), Hex("#3C3F44"), {}, false }; }
	HostColors LightHost() { return { Hex("#F5F5F7"), Hex("#202124"), Hex("#C8C8CC"), {}, false }; }
}

TEST(RedSquirrelColor, ContrastOfBlackAndWhiteIsTwentyOne)
{
	EXPECT_NEAR(ContrastRatio(Rgba{ 0, 0, 0, 1 }, Rgba{ 1, 1, 1, 1 }), 21.0f, 0.01f);
}

TEST(RedSquirrelColor, HslRoundTripKeepsTheColor)
{
	const Rgba original = Hex("#D2552B");
	const Rgba back = FromHsl(ToHsl(original));
	EXPECT_NEAR(back.red, original.red, 0.002f);
	EXPECT_NEAR(back.green, original.green, 0.002f);
	EXPECT_NEAR(back.blue, original.blue, 0.002f);
}

TEST(RedSquirrelColor, EnsureContrastLiftsUnreadableText)
{
	const Rgba surface = Hex("#1E1F22");
	const Rgba fixed = EnsureContrast(Hex("#303035"), surface, 4.5f);
	EXPECT_GE(ContrastRatio(fixed, surface), 4.5f);
}

TEST(RedSquirrelColor, ParseHexRejectsBadInput)
{
	Rgba color{ 0.5f, 0.5f, 0.5f, 1 };
	EXPECT_FALSE(ParseHex("D2552B", color));
	EXPECT_FALSE(ParseHex("#D2552G", color));
	EXPECT_NEAR(color.red, 0.5f, 0.0001f);
	EXPECT_TRUE(ParseHex("#FF000080", color));
	EXPECT_NEAR(color.alpha, 128.0f / 255.0f, 0.001f);
}

TEST(RedSquirrelTheme, DetectsDarkAndLightHosts)
{
	EXPECT_TRUE(Resolve(DarkHost()).dark);
	EXPECT_FALSE(Resolve(LightHost()).dark);
}

TEST(RedSquirrelTheme, AllTextIsReadableInBothThemes)
{
	for (const HostColors& host : { DarkHost(), LightHost() })
	{
		const RedSquirrelTheme theme = Resolve(host);
		EXPECT_GE(ContrastRatio(theme.Get(Token::Text), theme.Get(Token::Surface2)), MinimumTextContrast);
		EXPECT_GE(ContrastRatio(theme.Get(Token::TextSecondary), theme.Get(Token::Surface1)), MinimumTextContrast);
		EXPECT_GE(ContrastRatio(theme.Get(Token::SynKeyword), theme.Get(Token::Surface2)), MinimumTextContrast);
		for (int phase = 0; phase < static_cast<int>(Phase::Count); ++phase)
		{
			const PillColors& pill = theme.PhasePill(static_cast<Phase>(phase));
			EXPECT_GE(ContrastRatio(pill.text, pill.fillStart), 3.0f);
		}
	}
}

TEST(RedSquirrelTheme, SurfacesStepAwayFromTheBackground)
{
	const RedSquirrelTheme dark = Resolve(DarkHost());
	EXPECT_GT(RelativeLuminance(dark.Get(Token::Surface2)), RelativeLuminance(dark.Get(Token::Surface0)));
	const RedSquirrelTheme light = Resolve(LightHost());
	EXPECT_LT(RelativeLuminance(light.Get(Token::Surface2)), RelativeLuminance(light.Get(Token::Surface0)));
}

TEST(RedSquirrelTheme, PhaseKeepsItsHueAcrossThemes)
{
	const float darkHue = ToHsl(Resolve(DarkHost()).PhasePill(Phase::Planning).text).hueDegrees;
	const float lightHue = ToHsl(Resolve(LightHost()).PhasePill(Phase::Planning).text).hueDegrees;
	EXPECT_NEAR(darkHue, lightHue, 3.0f);
}

TEST(RedSquirrelTheme, TintsAreSolidMixesNotAlpha)
{
	const RedSquirrelTheme theme = Resolve(DarkHost());
	EXPECT_NEAR(theme.Get(Token::UserTintStart).alpha, 1.0f, 0.0001f);
	EXPECT_NEAR(theme.Get(Token::DiffAdd).alpha, 1.0f, 0.0001f);
}

TEST(RedSquirrelTheme, HostAccentWinsOverTheDefault)
{
	HostColors host = DarkHost();
	host.accent = Hex("#3D7EFF");
	host.hasAccent = true;
	EXPECT_NEAR(Resolve(host).Get(Token::Accent).blue, 1.0f, 0.001f);
	EXPECT_NEAR(Resolve(DarkHost()).Get(Token::Accent).red, Hex("#D2552B").red, 0.001f);
}

TEST(RedSquirrelTheme, OverridesApplyAndProblemsAreReportedNotFatal)
{
	std::vector<std::string> problems;
	const Overrides overrides = Overrides::Parse(
		"# my team colours\n[theme]\naccent = \"#00FF00\"\nradius_medium = 12\n"
		"surface1 = \"not-a-colour\"\nmystery = 3\nbroken line\n", &problems);
	const RedSquirrelTheme theme = Resolve(DarkHost(), overrides, 1.0f, &problems);
	EXPECT_NEAR(theme.Get(Token::Accent).green, 1.0f, 0.001f);
	EXPECT_NEAR(theme.metrics.radiusMedium, 12.0f, 0.001f);
	EXPECT_EQ(problems.size(), 3u);   // broken line, bad colour, unknown key
}

TEST(RedSquirrelTheme, MetricsScaleWithTheHost)
{
	const RedSquirrelTheme theme = Resolve(DarkHost(), {}, 1.5f);
	EXPECT_NEAR(theme.metrics.Space(4), 24.0f, 0.001f);
	EXPECT_NEAR(theme.metrics.Space(99), 48.0f, 0.001f);
}

TEST(RedSquirrelTheme, OverridesUpdateKeepsCommentsAndOtherLines)
{
	const std::string updated = Overrides::Update("# my colours\naccent = \"#336699\"\nreduce_motion = false\n",
		{ { "reduce_motion", "true" }, { "show_mascot", "false" } });
	EXPECT_EQ(updated, "# my colours\naccent = \"#336699\"\nreduce_motion = true\nshow_mascot = false\n");
	const Overrides parsed = Overrides::Parse(updated);
	EXPECT_EQ(parsed.values.at("accent"), "#336699");
	EXPECT_EQ(parsed.values.at("show_mascot"), "false");
}

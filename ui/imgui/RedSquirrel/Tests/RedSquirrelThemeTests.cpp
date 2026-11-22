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
	EXPECT_NEAR(Resolve(DarkHost()).Get(Token::Accent).red, Hex("#E0763A").red, 0.001f);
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

TEST(RedSquirrelLook, ClassicIsTheDefaultAndCrispIsChosenInUiToml)
{
	EXPECT_EQ(Resolve(DarkHost()).look, Look::Classic);
	EXPECT_FALSE(Resolve(DarkHost()).Crisp());
	EXPECT_TRUE(Resolve(DarkHost(), Overrides::Parse("look = crisp")).Crisp());
	EXPECT_FALSE(Resolve(DarkHost(), Overrides::Parse("look = classic")).Crisp());
	std::vector<std::string> problems;
	EXPECT_FALSE(Resolve(DarkHost(), Overrides::Parse("look = shiny"), 1.0f, &problems).Crisp());
	ASSERT_EQ(problems.size(), 1u);
	EXPECT_NE(problems.front().find("look"), std::string::npos);
	problems.clear();
	Resolve(DarkHost(), Overrides::Parse("look = crisp\nmotion_fast = 0.1\nmotion_slow = 0.3"), 1.0f, &problems);
	EXPECT_TRUE(problems.empty());   // the new keys are known keys
}

TEST(RedSquirrelLook, ClassicColoursDoNotMoveWhenTheLookKeyIsAbsentOrClassic)
{
	const RedSquirrelTheme plain = Resolve(DarkHost());
	const RedSquirrelTheme classic = Resolve(DarkHost(), Overrides::Parse("look = classic"));
	for (size_t index = 0; index < static_cast<size_t>(Token::Count); ++index)
	{
		EXPECT_FLOAT_EQ(plain.colors[index].red, classic.colors[index].red) << TokenName(static_cast<Token>(index));
		EXPECT_FLOAT_EQ(plain.colors[index].green, classic.colors[index].green);
		EXPECT_FLOAT_EQ(plain.colors[index].blue, classic.colors[index].blue);
	}
}

TEST(RedSquirrelLook, CrispTextIsReadableOnEverySurfaceAndTheSurfacesStepUp)
{
	const RedSquirrelTheme theme = Resolve(DarkHost(), Overrides::Parse("look = crisp"));
	for (const Token surface : { Token::Surface0, Token::Surface1, Token::Surface2 })
		for (const Token text : { Token::Text, Token::TextSecondary, Token::TextMuted })
			EXPECT_GE(ContrastRatio(theme.Get(text), theme.Get(surface)), MinimumTextContrast) << TokenName(text) << " on " << TokenName(surface);
	EXPECT_LT(RelativeLuminance(theme.Get(Token::Surface0)), RelativeLuminance(theme.Get(Token::Surface1)));
	EXPECT_LT(RelativeLuminance(theme.Get(Token::Surface1)), RelativeLuminance(theme.Get(Token::Surface2)));
	// A token named in ui.toml still wins over the look's own colour.
	const RedSquirrelTheme tuned = Resolve(DarkHost(), Overrides::Parse("look = crisp\naccent = #3366FF"));
	EXPECT_NEAR(tuned.Get(Token::Accent).blue, 1.0f, 0.01f);
}

TEST(RedSquirrelLook, ALightHostKeepsItsDerivedColoursInTheCrispLook)
{
	const RedSquirrelTheme classic = Resolve(LightHost());
	const RedSquirrelTheme crisp = Resolve(LightHost(), Overrides::Parse("look = crisp"));
	EXPECT_TRUE(crisp.Crisp());
	EXPECT_FLOAT_EQ(classic.Get(Token::Surface1).red, crisp.Get(Token::Surface1).red);
	EXPECT_FLOAT_EQ(classic.Get(Token::Accent).red, crisp.Get(Token::Accent).red);
}

TEST(RedSquirrelMotion, BlendArrivesAfterTheDurationAtAnyFrameRate)
{
	EXPECT_FLOAT_EQ(MotionBlend(0.0f, 0.12f), 0.0f);    // no time passed: no movement
	EXPECT_FLOAT_EQ(MotionBlend(0.016f, 0.0f), 1.0f);   // no duration: there at once
	for (const float frame : { 1.0f / 30.0f, 1.0f / 60.0f, 1.0f / 144.0f })
	{
		float shown = 0.0f;
		for (float elapsed = 0.0f; elapsed < 0.12f; elapsed += frame)
			shown += (1.0f - shown) * MotionBlend(frame, 0.12f);
		EXPECT_GT(shown, 0.97f) << "frame " << frame;
		EXPECT_LE(shown, 1.0f);
	}
	// One step never overshoots, however long the frame was.
	EXPECT_LE(MotionBlend(5.0f, 0.12f), 1.0f);
	EXPECT_GT(MotionBlend(5.0f, 0.12f), 0.99f);
}

TEST(RedSquirrelTheme, StartScaleTakesTheMonitorsUnlessUiTomlSaysOtherwise)
{
	Overrides none;
	EXPECT_FLOAT_EQ(StartScale(none, 1.0f), 1.0f);
	EXPECT_FLOAT_EQ(StartScale(none, 1.25f), 1.25f);
	EXPECT_FLOAT_EQ(StartScale(none, 1.5f), 1.5f);
	EXPECT_FLOAT_EQ(StartScale(none, 1.75f), 1.75f);   // any scale Windows offers, not only the usual three
	// Nothing sensible detected: as designed. Far out of range: held to the range.
	EXPECT_FLOAT_EQ(StartScale(none, 0.0f), 1.0f);
	EXPECT_FLOAT_EQ(StartScale(none, -2.0f), 1.0f);
	EXPECT_FLOAT_EQ(StartScale(none, 9.0f), kLargestScale);

	// ui.toml wins over the monitor, so one PC can run the suite at 100, 125 and 150 %.
	Overrides chosen;
	chosen.values["scale"] = "1.25";
	EXPECT_FLOAT_EQ(StartScale(chosen, 1.0f), 1.25f);
	chosen.values["scale"] = "1.0";
	EXPECT_FLOAT_EQ(StartScale(chosen, 1.5f), 1.0f);
}

TEST(RedSquirrelTheme, AWrongScaleIsReportedAndTheMonitorsIsUsed)
{
	for (const char* wrong : { "big", "", "0.2", "4", "1.25x" })
	{
		Overrides chosen;
		chosen.values["scale"] = wrong;
		std::vector<std::string> problems;
		EXPECT_FLOAT_EQ(StartScale(chosen, 1.5f, &problems), 1.5f) << wrong;
		EXPECT_EQ(problems.size(), 1u) << wrong;
	}
	// Known to the theme too: a good value is no "unknown key", a wrong one is named once.
	Overrides chosen;
	chosen.values["scale"] = "1.5";
	std::vector<std::string> problems;
	Resolve(DarkHost(), chosen, 1.0f, &problems);
	EXPECT_TRUE(problems.empty());
	chosen.values["scale"] = "huge";
	Resolve(DarkHost(), chosen, 1.0f, &problems);
	EXPECT_EQ(problems.size(), 1u);
}

TEST(RedSquirrelTheme, TheArrivalTimingsAreUiTomlValues)
{
	const RedSquirrelTheme usual = Resolve(DarkHost());
	EXPECT_FLOAT_EQ(usual.metrics.motionFast, 0.12f);
	EXPECT_FLOAT_EQ(usual.metrics.motionPage, 0.16f);
	EXPECT_FLOAT_EQ(usual.metrics.motionCard, 0.16f);
	EXPECT_FLOAT_EQ(usual.metrics.motionStagger, 0.02f);
	EXPECT_FLOAT_EQ(usual.metrics.motionStrength, 0.6f);

	Overrides chosen;
	chosen.values["motion_page"] = "0.1";
	chosen.values["motion_card"] = "0.2";
	chosen.values["motion_stagger"] = "0";
	chosen.values["motion_strength"] = "0.3";
	std::vector<std::string> problems;
	const RedSquirrelTheme tuned = Resolve(DarkHost(), chosen, 1.0f, &problems);
	EXPECT_TRUE(problems.empty());
	EXPECT_FLOAT_EQ(tuned.metrics.motionPage, 0.1f);
	EXPECT_FLOAT_EQ(tuned.metrics.motionCard, 0.2f);
	EXPECT_FLOAT_EQ(tuned.metrics.motionStagger, 0.0f);
	EXPECT_FLOAT_EQ(tuned.metrics.motionStrength, 0.3f);
}

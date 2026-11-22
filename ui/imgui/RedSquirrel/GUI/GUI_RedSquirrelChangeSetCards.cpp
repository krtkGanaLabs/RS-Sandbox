#include "GUI_RedSquirrelChangeSetCards.h"

#include <algorithm>

#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		void PushCode(ImFont* font)
		{
			if (font == nullptr)
			{
				return;
			}
#if IMGUI_VERSION_NUM >= 19200
			ImGui::PushFont(font, 0.0f);
#else
			ImGui::PushFont(font);
#endif
		}

		void PopCode(ImFont* font)
		{
			if (font != nullptr)
			{
				ImGui::PopFont();
			}
		}

		Token ChangeTone(const std::string& change)
		{
			if (change == "added")
			{
				return Token::Success;
			}
			if (change == "removed")
			{
				return Token::Error;
			}
			if (change == "signature changed" || change == "bases changed" || change == "declaration changed")
			{
				return Token::Warning;
			}
			return Token::Info;
		}

		std::string ShortName(const std::string& qualifiedName)
		{
			std::string name = qualifiedName;
			for (std::size_t at; (at = name.find("(anonymous)::")) != std::string::npos;)
			{
				name.erase(at, 13);
			}
			const std::size_t colons = name.rfind("::");
			const std::size_t classColons = colons == std::string::npos || colons == 0 ? std::string::npos : name.rfind("::", colons - 1);
			return (classColons == std::string::npos ? name : name.substr(classColons + 2));   // Class::method, not the namespaces
		}

		const Json& ArrayOf(const Json& object, const char* key)
		{
			static const Json none = Json::array();
			return (object.contains(key) && object.at(key).is_array() ? object.at(key) : none);
		}
	}

	std::string DrawChangeCards(const RedSquirrelTheme& theme, const Json& changeSet, ImFont* codeFont, const OpenSymbol& openName)
	{
		std::string clicked;
		const Json& symbols = ArrayOf(changeSet, "symbols");
		if (symbols.empty())
		{
			return clicked;
		}
		if (!changeSet.value("headCheckedOut", true))
			Banner(theme, Token::Warning, "Not checked out", ("The branch's head is not what is checked out (" + changeSet.value("checkedOut", std::string()) +
				"). Callers of removed or renamed symbols come from the checked-out tree; check out the branch for the head's own callers.").c_str());
		SectionTitle(theme, "Changes");
		TextDisabledWrapped("%zu %s, compared symbol by symbol: moving or re-indenting is not a change", symbols.size(), (symbols.size() == 1 ? "symbol" : "symbols"));

		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		const float available = ImGui::GetContentRegionAvail().x;
		const float minWidth = theme.metrics.Scaled(280.0f);
		// As many columns as fit, but no more than there are cards: two changes take the width between them.
		const int columns = (std::max)(1, (std::min)(static_cast<int>(symbols.size()), static_cast<int>((available + spacing) / (minWidth + spacing))));
		const float cardWidth = (available - spacing * static_cast<float>(columns - 1)) / static_cast<float>(columns);

		for (std::size_t index = 0; index < symbols.size(); ++index)
		{
			const Json& symbol = symbols[index];
			const std::string name = symbol.value("qualifiedName", std::string());
			const std::string change = symbol.value("change", std::string());
			const int line = symbol.value("headLine", 0) > 0 ? symbol.value("headLine", 0) : symbol.value("baseLine", 0);
			if (index % static_cast<std::size_t>(columns) != 0)
			{
				ImGui::SameLine();
			}
			ImGui::PushID(static_cast<int>(index));
			if (BeginFlatCard(theme, "##change", cardWidth))
			{
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cardWidth - theme.metrics.Scaled(24.0f));
				const std::string detail = symbol.value("detail", std::string());
				StatusChip(theme, (detail.empty() ? change : change + " · " + detail).c_str(), ChangeTone(change));   // "declaration changed · `const` added"
				ImGui::SameLine();
				TextDisabledWrapped("%s", symbol.value("kind", std::string()).c_str());
				if (Link(theme, "##name", ShortName(name).c_str(), codeFont))
				{
					clicked = name;
					if (openName)
					{
						openName(name);
					}
				}
				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("%s\nOpen its Atlas page", name.c_str());
				}
				TextDisabledWrapped("%s:%d", symbol.value("relPath", std::string()).c_str(), line);

				const Json& callers = ArrayOf(symbol, "callers");
				const auto inChange = std::count_if(callers.begin(), callers.end(), [](const Json& caller) { return caller.value("changedToo", false); });
				const std::size_t outside = callers.size() - static_cast<std::size_t>(inChange);
				const std::size_t tests = ArrayOf(symbol, "testsReaching").size();
				TextColoredWrapped(ToVec4(theme.Get(outside > 0 && change != "body changed" ? Token::Warning : Token::TextSecondary)),
					ICON_FA_ARROW_RIGHT_TO_BRACKET "  %zu %s outside the change%s   " ICON_FA_FLASK "  %zu %s",
					outside, (outside == 1 ? "caller" : "callers"), inChange > 0 ? (" (+" + std::to_string(inChange) + " in it)").c_str() : "", tests, (tests == 1 ? "test" : "tests"));
				if (symbol.value("callersFrom", std::string()) == "checked-out tree")
				{
					TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_CODE_BRANCH "  callers from the checked-out tree");
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("The index describes what is checked out, not this branch's head.");
				}

				const std::string before = symbol.value("baseSignature", std::string());
				const std::string after = symbol.value("headSignature", std::string());
				if ((change == "signature changed" || change == "declaration changed") && !before.empty() && before != after)
				{
					PushCode(codeFont);
					TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "− %s", before.c_str());
					TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "+ %s", after.c_str());
					PopCode(codeFont);
				}
				const Json& overrides = ArrayOf(symbol, "overrides");
				if (!overrides.empty())
				{
					TextDisabledWrapped(ICON_FA_CODE_BRANCH "  overridden in %zu", overrides.size());
				}
				ImGui::PopTextWrapPos();
			}
			EndFlatCard();
			ImGui::PopID();
		}
		return clicked;
	}

	void DrawChangeChecks(const RedSquirrelTheme& theme, const Json& changeSet, ImFont* codeFont)
	{
		const Json& checks = ArrayOf(changeSet, "checks");
		if (checks.empty())
		{
			return;
		}
		ImGui::Spacing();
		TextDisabledWrapped("From the change set");
		for (const Json& check : checks)
		{
			const std::string tone = check.value("tone", std::string());
			const Token colour = tone == "watch" ? Token::Warning : tone == "thread" ? Token::Info : Token::TextMuted;
			TextColoredWrapped(ToVec4(theme.Get(colour)), "%s",
				tone == "watch" ? ICON_FA_TRIANGLE_EXCLAMATION : tone == "thread" ? ICON_FA_SHUFFLE : ICON_FA_CIRCLE_INFO);
			ImGui::SameLine();
			DrawMarkdown(theme, ParseMarkdown(check.value("text", std::string())), ImGui::GetContentRegionAvail().x, codeFont);
		}
	}

	void DrawWindowsCheck(const RedSquirrelTheme& theme, const Json& run)
	{
		const std::string status = run.is_object() ? run.value("status", "") : std::string();
		if (BeginSectionCard(theme, "##windowsCheck", "Windows check",
			{ !run.is_object() ? HeaderChip{ "Not run", ChipState::Neutral }
				: HeaderChip{ status, status == "passed" ? ChipState::Ok : status == "failed" ? ChipState::Bad : ChipState::Warn } }))
		{
			if (!run.is_object())
			{
				EmptyState(theme, ICON_FA_DESKTOP, "Not run for this commit. rstest run windows-check on the Windows PC fills it.");
				EndSectionCard();
				return;
			}
			int passed = 0;
			int failed = 0;
			int skipped = 0;
			for (const Json& test : ArrayOf(run, "tests"))
			{
				const std::string result = test.value("status", "");
				++(result == "passed" ? passed : result == "failed" ? failed : skipped);
			}
			const long long milliseconds = run.contains("durationMs") ? run.value("durationMs", 0LL) : run.value("ms", 0LL);
			TextDisabledWrapped("%d passed · %d failed · %d skipped · %lld s · %s%s", passed, failed, skipped, milliseconds / 1000,
				run.value("commit", "").substr(0, 9).c_str(), run.contains("startedUtc") || run.contains("started")
					? ("  ·  " + run.value("startedUtc", run.value("started", ""))).c_str() : "");
			for (const Json& test : ArrayOf(run, "tests"))
			{
				if (test.value("status", "") != "failed")
					continue;
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), ICON_FA_CIRCLE_XMARK "  %s", test.value("name", "").c_str());
				if (const std::string failure = test.value("failure", ""); !failure.empty())
					TextDisabledWrapped("%s", failure.c_str());
			}
			if (const std::string folder = run.value("folder", ""); !folder.empty())
				KeyValue(theme, "Report", folder, nullptr);
		}
		EndSectionCard();
	}

	void DrawTestsToRun(const RedSquirrelTheme& theme, const Json& changeSet, ImFont* codeFont, const OpenSymbol& openName)
	{
		if (!changeSet.contains("symbols"))
		{
			return;
		}
		const Json& tests = ArrayOf(changeSet, "tests");
		if (BeginSectionCard(theme, "##testsToRun", "Tests to run", { HeaderChip{ std::to_string(tests.size()), tests.empty() ? ChipState::Warn : ChipState::Info } }))
		{
			if (tests.empty())
			{
				EmptyState(theme, ICON_FA_FLASK, "No test reaches the changed symbols through the index.");
			}
			for (std::size_t index = 0; index < tests.size(); ++index)
			{
				const Json& test = tests[index];
				const std::string name = test.value("test", std::string());
				ImGui::PushID(static_cast<int>(index));
				if (Link(theme, "##test", ShortName(name).c_str(), codeFont) && openName)
				{
					openName(name);
				}
				std::string reaches;
				for (const Json& symbol : ArrayOf(test, "symbols"))
				{
					reaches += (reaches.empty() ? "" : ", ") + ShortName(symbol.get<std::string>());
				}
				TextDisabledWrapped("reaches %s", reaches.c_str());
				ImGui::PopID();
			}
			TextDisabledWrapped("Tests at the top of the callers' paths, from the index of the checked-out tree.");
		}
		EndSectionCard();
	}
}

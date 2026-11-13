#pragma once

// The RedSquirrel design system's building blocks (approved pilot: Git > Overview and Tests > Static). Pages are built
// from these only, so every page gets the same cards, chips, buttons and spacing. All colours come from the theme the
// place passes in (PlaceTheme gives it the place's accent), all sizes from theme.metrics / TextRole. Spacing is 4/8/12/16/24.
//
//   PageHeader        icon in a round accent-tinted badge, the page title, one muted line under it. Once per page, on top.
//   BeginSectionCard  a card (1px border, 10 px corners) with a header row: accent bar, title, chips at the right, a separator.
//   EndSectionCard    ends it. Cards do not nest. Put cards side by side with BeginCardColumns.
//   BeginCardColumns  one or two columns of cards, by the width; NextCardCell moves to the next card; EndCardColumns ends.
//   KeyValue          a muted label in a fixed column and the value fitted to the rest ("..." and a tooltip when cut).
//   KeyLabel          only the label of a KeyValue row and the cursor moved to the value column: for a value of chips or buttons.
//   StateChip         a dot and a word on a tinted pill (ChipState: Ok, Warn, Bad, Info, Neutral). Inline, SameLine-friendly.
//   LevelPill         the small "L0" .. "L3" pill of a check's level (L0 red, L1 amber, L2 blue, L3 grey); atRight puts it at
//                     the right edge of the card on the current line.
//   InfoBanner        a full-width tinted note with a state colour ("Demo data: ... is not connected yet"); wraps.
//   SectionLabel      small uppercase muted text that names a group inside a card; GroupSeparator draws the line between groups (tight: between rows of one list).
//   PrimaryButton     the one main action of a card: filled in the place accent. SecondaryButton: panel fill + border, every other action.
//   BeginSplitPane    a left pane of fixed width, a 1px divider, a right pane: SplitPaneNext() between them, EndSplitPane() at the end.
//   EmptyState        a small icon badge and one sentence: what is missing and what to do. Instead of a bare muted line.
//   SeverityMark      a finding's severity as its coloured icon (red bug, amber triangle, blue info), inline.
//   IconLabel         an icon in a tone, then the text: list rows and labels (icons from GUI_RedSquirrelIcons.h).
// Icons: a card title, a chip and a banner can carry one (banners pick theirs from the state); pass null for none.
// The segmented control (SegmentedControl in Widgets.h) wears the same look: tinted active segment, 8 px corners.
// Text drawn by these goes through ImGui's text calls, so click scripts can still `expect text` and find items by label.

#include <string>
#include <vector>

#include "GUI_RedSquirrelWidgets.h"

struct ImFont;

namespace redsquirrel
{
	enum class ChipState { Ok, Warn, Bad, Info, Neutral };
	Token ChipTone(ChipState state);   // Success, Warning, Error, Info, TextMuted

	struct HeaderChip
	{
		std::string text;
		ChipState state = ChipState::Neutral;
		const char* icon = nullptr;   // instead of the dot
	};

	void PageHeader(const RedSquirrelTheme& theme, const char* icon, const char* title, const char* oneLine);

	// `id` must be unique on the page. Returns what BeginChild returns: call EndSectionCard() always.
	bool BeginSectionCard(const RedSquirrelTheme& theme, const char* id, const char* title, const std::vector<HeaderChip>& chips = {},
		const char* icon = nullptr);
	void EndSectionCard();

	// Cards in a grid of one or two columns (two when the page is wide enough). Returns the column count.
	int BeginCardColumns(const RedSquirrelTheme& theme, const char* id);
	void NextCardCell();
	void EndCardColumns();

	// `font` null: the current font; pass the code font for paths, hashes and branch names.
	void KeyValue(const RedSquirrelTheme& theme, const char* label, const std::string& value, ImFont* font = nullptr);

	void KeyLabel(const RedSquirrelTheme& theme, const char* label);
	void StateChip(const RedSquirrelTheme& theme, const char* text, ChipState state, const char* icon = nullptr);
	void LevelPill(const RedSquirrelTheme& theme, int level, bool atRight = false);
	void InfoBanner(const RedSquirrelTheme& theme, ChipState state, const char* text);

	void SectionLabel(const RedSquirrelTheme& theme, const char* text);
	void GroupSeparator(const RedSquirrelTheme& theme, bool tight = false);   // tight: 4 px each side, between list rows

	bool PrimaryButton(const RedSquirrelTheme& theme, const char* label, bool enabled = true);
	bool SecondaryButton(const RedSquirrelTheme& theme, const char* label);

	bool BeginSplitPane(const RedSquirrelTheme& theme, const char* id, float leftWidth);
	void SplitPaneNext(const RedSquirrelTheme& theme);
	void EndSplitPane();

	void EmptyState(const RedSquirrelTheme& theme, const char* icon, const char* sentence);

	Token SeverityTone(const char* severity);   // error: Error, warning: Warning, else Info
	void SeverityMark(const RedSquirrelTheme& theme, const char* severity);
	void IconLabel(const RedSquirrelTheme& theme, const char* icon, Token tone, const char* text);
}

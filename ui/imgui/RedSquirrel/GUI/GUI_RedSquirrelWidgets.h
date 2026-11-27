#pragma once

#include <cstdint>
#include <optional>

#include <string>
#include <vector>

#include "GUI_RedSquirrelThemeRuntime.h"

struct ImFont;

namespace redsquirrel
{
	enum class StatusState { Unchecked, Checking, Ready, Failed };

	// Small round status light. Ready glows softly; Checking breathes.
	void StatusDot(const RedSquirrelTheme& theme, StatusState state, const char* tooltip);

	// Icon-only button (Font Awesome glyph). The tooltip names what it does.
	// A button whose label is only an icon: no side padding, so a square button smaller than icon + padding still
	// centres the icon (ImGui otherwise starts the label at the padding and pushes it off-centre).
	bool IconOnlyButton(const char* label, const ImVec2& size);
	bool IconButton(const char* id, const char* icon, const char* tooltip);

	// Rounded gradient pill with text; breathes while `busy`.
	void Pill(const RedSquirrelTheme& theme, const PillColors& colors, const char* text, bool busy = false);

	// Rounded gradient card around whatever is drawn between the two calls. Cards do not nest.
	void BeginCard(const RedSquirrelTheme& theme);
	void EndCard(const RedSquirrelTheme& theme);
	float CardInnerWidth();   // usable width inside the open card

	// Square icon button for the navigator rail: soft hover, accent bar when selected.
	bool RailButton(const RedSquirrelTheme& theme, const char* id, const char* icon, const char* tooltip, bool selected);

	// One full-width list row: rounded pill on hover or when selected, icon, label, muted trailing text.
	// Right-click opens a context menu if the caller calls BeginPopupContextItem() right after.
	bool NavRow(const RedSquirrelTheme& theme, const char* id, const char* icon, const char* label,
		const char* trailing = nullptr, bool selected = false, float indent = 0.0f, bool muted = false, Token iconTone = Token::TextSecondary);

	// A file's icon and colour by what it is (C++, Markdown, HTML, CMake, data, a picture, ...), as VS Code shows them.
	const char* FileKindIcon(const std::string& kindId);
	Token FileKindTone(const std::string& kindId);

	// The RedSquirrel look for everything drawn while it lives: the spec's rounding, padding and spacing, and the
	// ImGui colours mapped to the theme's tokens. The tokens follow the host, so inside APACE it still blends in;
	// nothing global changes, and the host's own windows keep their style.
	// The standalone app is its own host: the frame around the panels (menu bar, dock tabs, title bars, scrollbars,
	// splitters) gets the RedSquirrel colours too, instead of Dear ImGui's blue. The colours the theme reads from the host
	// (window background, text, border) are left alone. Not for the embedded mode: there the host owns its frame.
	// Begin() for a window that floats over the panels (Flows, Settings, Diff): a rounded edge and a hairline border
	// so it reads as a sheet on top, in both themes. End it with ImGui::End() as usual.
	bool BeginFloatingWindow(const RedSquirrelTheme& theme, const char* name, bool* open, ImGuiWindowFlags flags = 0);

	void ApplyAppChrome(const RedSquirrelTheme& theme);

	class StyleScope
	{
	public:
		explicit StyleScope(const RedSquirrelTheme& theme);
		~StyleScope();
		StyleScope(const StyleScope&) = delete;
		StyleScope& operator=(const StyleScope&) = delete;

	private:
		int vars = 0;
		int colors = 0;
	};

	// Exclusive choice as one rounded strip of buttons, instead of radio buttons. Returns true when it changed.
	// `width` above 0 stretches it to that width (a panel's full width), the room shared out over the segments.
	bool SegmentedControl(const RedSquirrelTheme& theme, const char* id, const char* const* labels, int count, int* selected, float width = 0.0f);
	// Widths for a row of controls that fills `total` exactly: each as wide as its label needs, the rest of the room
	// shared out equally, the item spacing between them. So a row lines up with the full-width control above it.
	std::vector<float> RowWidths(const RedSquirrelTheme& theme, const std::vector<const char*>& labels, float total);

	// A small number with - and + around it, instead of a slider: "2 steps". Returns true when it changed.
	bool Stepper(const RedSquirrelTheme& theme, const char* id, int* value, int minimum, int maximum, const char* unit);

	// A rounded note with a coloured label: "Thread  ChooseNext is called from several threads...".
	void Banner(const RedSquirrelTheme& theme, Token tone, const char* label, const char* text);

	// A small outlined tag after text on the same line, e.g. "AI".
	void Tag(const RedSquirrelTheme& theme, const char* text);

	// A small rounded button in one tone (a tinted fill, the text in the tone): a state that can be clicked, such
	// as Offline / Connected in the header. Returns true when clicked.
	bool StatusChip(const RedSquirrelTheme& theme, const char* label, Token tone);

	// An on/off switch like a phone's: the knob slides and the track fades to the "on" colour. size 1 is
	// a row's height; the start pop-up uses a larger one. Returns true when it was flipped this frame.
	// offTinted: off is a state of its own (the start setup's Offline), so its track is green, not grey.
	bool Switch(const RedSquirrelTheme& theme, const char* id, bool* value, bool enabled = true, float size = 1.0f, Token onTone = Token::Success,
		const char* knobIcon = nullptr, bool offTinted = false);

	// One card of a grid: a title, a muted line on the right ("595 files · library"), a sentence, and a muted
	// last line ("NodeContext, ggml_backend_registry"). The whole card is a button.
	enum class CardShape { Rounded, Header, Footer, Context };

	struct GridCard
	{
		std::string title;
		std::string meta;
		std::string text;
		std::string extra;
		Token accent = Token::Border;   // the outline, e.g. Accent for "changed in review"
		std::string badge;              // a small chip after the title, e.g. "changed in review"
		float fade = 1.0f;              // how strongly it is drawn: recent work full, older work fainter (AgeFade)
		CardShape shape = CardShape::Rounded;   // a header rounds on top, a footer at the bottom
	};

	// One part of a prompt as it is sent: headers on top, the body, footers at the bottom. Drawn as one stack of
	// boxes, the first header rounded on top and the last footer at the bottom, each kind in its own colour.
	// (Not named PromptPart: RSCore has a PromptPart of its own, and two structs of one name in one namespace made the linker
	// merge their vector code and corrupted the heap the first time a prompt-parts step was read.)
	struct PromptStackPart
	{
		std::string label;   // "Header · House style"
		std::string text;
	};
	void PromptStack(const RedSquirrelTheme& theme, const std::vector<PromptStackPart>& headers, const std::vector<PromptStackPart>& contexts, const PromptStackPart& body,
		const std::vector<PromptStackPart>& footers);
	// The colours of the two kinds, shared by the cards, the stack and the flow nodes' caps.
	Token HeaderTone();
	Token FooterTone();
	Token ContextTone();
	// A round button beside a text box. Hovering it shows the shapes the typed text can be kept as: a header (before
	// every request), a footer (after it) or a context card (between them and the brief). Returns the one picked.
	std::optional<CardShape> KeepAsButton(const RedSquirrelTheme& theme, const char* id, bool enabled, float size);   // context cards: pages and texts between the headers and the brief

	// Each place has its own accent, so the colour alone tells where you are, as an OS gives each app its tint. Home
	// and the chat keep the squirrel's copper. PlaceTheme is the base theme with that accent; off, the base itself.
	enum class Place { Home, Atlas, Review, Memory, Flows, Settings, Chat, Git, Tests, Jobs };
	Rgba PlaceColour(Place place, bool dark);
	RedSquirrelTheme PlaceTheme(const RedSquirrelTheme& base, Place place, bool on);
	// While a place is drawn: ImGui's own accent colours (check marks, sliders, selection) follow its accent too.
	class PlaceColours
	{
	public:
		explicit PlaceColours(const RedSquirrelTheme& placeTheme);
		~PlaceColours();
		PlaceColours(const PlaceColours&) = delete;
		PlaceColours& operator=(const PlaceColours&) = delete;
	};

	// A filled capsule button in a colour of its own (New chat): white words on the colour, a little lighter on hover.
	bool PillButton(const RedSquirrelTheme& theme, const char* label, const Rgba& fill, float width = -1.0f);

	// The layout grid. Everything sits on 4 px steps; every control in a row (buttons, pills, switches, segmented
	// controls, the camera, the send button, text boxes) is one height, ControlHeight(), with 8 px between controls
	// and between rows. StyleScope sets ImGui's frame to the same height, so ImGui::Button and our own controls line up.
	float GridUnit(const RedSquirrelTheme& theme);        // 4 px, scaled
	float ControlHeight(const RedSquirrelTheme& theme);   // 28 px, scaled: 7 grid units
	float ChipHeight(const RedSquirrelTheme& theme);      // 24 px: small buttons inside text (follow-ups, row actions)
	float RowHeight(const RedSquirrelTheme& theme);       // 32 px: list rows (the tree, chats, repositories)
	// Motion and depth, in one place, so a look is changed here and nowhere else.
	// Eased: a value kept per id that moves towards `target` and is there after about `seconds` (the theme's motionFast
	// when 0); with reduced motion it is the target at once. Call it every frame the thing is drawn.
	float Eased(const RedSquirrelTheme& theme, ImGuiID id, float target, float seconds = 0.0f);
	// 0..1 for the item just drawn (call it right after the item): eased in the crisp look, a plain 0 or 1 in the
	// classic one, so the classic look draws exactly as it always did.
	float HoverAmount(const RedSquirrelTheme& theme, bool hovered);
	// A soft shadow under a raised shape: a few wider, fainter rounded rectangles. `strength` is the darkest alpha.
	void SoftShadow(ImDrawList* drawList, ImVec2 min, ImVec2 max, float rounding, float spread, float strength);
	// A placeholder bar for something that is still loading, in place of a "..." text: a quiet shimmer, still with
	// reduced motion. height 0: one text line.
	void Skeleton(const RedSquirrelTheme& theme, float width, float height = 0.0f);
	// A short confirmation at the bottom right of the window, over everything: rises in, stays, fades out. `age` is
	// the seconds since it was triggered; call it every frame. False once it is over (nothing drawn).
	bool Toast(const RedSquirrelTheme& theme, const char* text, float age, float life = 2.0f);
	// Where a panel would say "Reading ..." while it waits: in the crisp look a few placeholder bars, and true; in the
	// classic look nothing, and false, so the caller writes its sentence as before:
	//   if (!LoadingPlaceholder(theme)) TextDisabledWrapped("Reading the callers...");
	bool LoadingPlaceholder(const RedSquirrelTheme& theme, int lines = 3);
	// A wait that says what it waits for. Where LoadingPlaceholder was: bars at first, from 2 s a line "<what>...  ·  5 s", and from
	// 20 s a dashed card with the reason (queue position, the index's progress, a cause the page knows), what is ready, and Retry.
	// `key` names the wait on its page (one per page spot); the clock starts when it is first drawn and starts again when it was
	// not drawn for a few frames. With a task id the hub tells the age, the progress and the place in the queue. Returns true in
	// the frame Retry was clicked: the caller starts its work again. Call it only while the thing is still being waited for.
	struct WaitingSpec
	{
		const char* key = "waiting";
		std::string what;                    // "Reading your branches"
		std::uint64_t task = 0;              // TaskHub id of the work waited for; 0: none known
		int done = 0;                        // progress when the caller knows it (the task's own wins when it has a total)
		int total = 0;
		std::string blocker;                 // "the index"
		bool needsIndex = false;             // the wait is for the index: while the index runs the block says "Waiting for the index 63 %"
		std::string reason;                  // a cause the page knows: "Azure DevOps not answering"
		std::vector<std::string> ready;      // what is ready already, listed in the slow card
		int lines = 3;                       // bars in the crisp look
		bool retry = true;                   // false: the page has nothing to start again
	};
	bool WaitingBlock(const RedSquirrelTheme& theme, const WaitingSpec& spec);
	// The main window tells every frame whether the index runs and how far it is (total 0 or less: no count). UI thread only.
	void WaitingSetIndexProgress(bool running, int done, int total);
	// Rows of one height, drawn by drawRow(index). Up to 200 rows every row is drawn, exactly as a plain loop would.
	// Above that only the rows in view are drawn (ImGuiListClipper): a list of thousands costs what a screenful costs.
	// A row must not depend on a row drawn before it; read what it needs from its index.
	template <typename DrawRow>
	void ClippedRows(std::size_t count, DrawRow&& drawRow)
	{
		constexpr std::size_t kDrawAllUpTo = 200;
		if (count <= kDrawAllUpTo)
		{
			for (std::size_t index = 0; index < count; ++index)
				drawRow(index);
			return;
		}
		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(count));
		while (clipper.Step())
			for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
				drawRow(static_cast<std::size_t>(row));
	}
	// A soft shadow around min..max and nothing inside it, for a shape that is already drawn (a window, a popup): the
	// shadow in four parts, each clipped to one side outside the rectangle. On the shape's own draw list it lies over
	// what is behind and under what is in front.
	void ShadowAround(ImDrawList* drawList, ImVec2 min, ImVec2 max, float rounding, float spread, float strength);
	// ImGui::Button and ImGui::Selectable themselves (the same label, id, size and return), plus the part the style
	// cannot do: in the crisp look the hover fades out when the mouse leaves, instead of dropping at once. The fade in
	// and the press tint come from the eased style colours of StyleScope. They add no item: IsItemHovered and the like
	// after the call still mean the button or the row. Outside a StyleScope, and with motion off, they are the ImGui
	// calls and nothing more.
	bool MotionButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f));
	bool MotionSelectable(const char* label, bool selected = false, ImGuiSelectableFlags flags = 0, const ImVec2& size = ImVec2(0.0f, 0.0f));
	bool MotionSelectable(const char* label, bool* selected, ImGuiSelectableFlags flags = 0, const ImVec2& size = ImVec2(0.0f, 0.0f));
	// A block that keeps its height: between the two calls draw what there is (a placeholder while loading, the content
	// after). The block is never shorter than `atLeast` nor than it has been before in this window, so what is under it
	// does not move when the content arrives, and a click aimed there still lands. Give `atLeast` the height of the
	// usual content. `id` names the block for its remembered height; it adds no item and no id of its own to click.
	void BeginSteadyHeight(const char* id);
	void EndSteadyHeight(float atLeast);

	// A small button on the grid, in place of ImGui::SmallButton (which is only as tall as the text): a neutral chip.
	bool ChipButton(const RedSquirrelTheme& theme, const char* label, float width = 0.0f);

	// One look for every pill and chip: the colour it wears, tinted (the colour mixed into the surface, words in the
	// colour) or solid (filled, white words), with or without a ring. Status chips, the mode pill, the palette's area
	// chips, the workspace and repository pills and the answer chips all draw through this, so a pill changes in one place.
	struct PillStyle
	{
		Rgba tone{};
		bool solid = false;
		float fill = 0.2f;          // tinted: how much of the colour at rest; the mouse adds hoverLift
		float hoverLift = 0.12f;
		bool outline = false;
		bool plainText = false;     // words in the text colour instead of the tone (a chip that is on)
		bool tag = false;           // a code name (class, file, branch): 6 px corners instead of a capsule
		float height = 0.0f;        // 0: the frame height
		Token surface = Token::Surface2;
	};
	PillStyle TintedPill(const RedSquirrelTheme& theme, Token tone, float fill = 0.2f);
	PillStyle SolidPill(const Rgba& colour);
	// The shape alone, for a pill with more than one label laid out by the caller (the workspace pill).
	// `rounding` below 0: half the height; a pill that opens downwards keeps its closed roundness.
	void DrawPillShape(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 min, ImVec2 max, const PillStyle& style, bool hovered,
		float rounding = -1.0f);
	// The same with the hover as an amount 0..1 (HoverAmount), for a pill that fades in under the mouse.
	void DrawPillShape(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 min, ImVec2 max, const PillStyle& style, float hoverAmount,
		float rounding = -1.0f);
	ImU32 PillTextColour(const RedSquirrelTheme& theme, const PillStyle& style);
	// A pill as one item with its label ("Ask##mode" keeps the id apart); width 0 fits the label. True when clicked.
	bool DrawPill(const RedSquirrelTheme& theme, const char* label, const PillStyle& style, float width = 0.0f);

	// A panel that opens while the mouse is on the item just drawn and stays while it is on the panel (closing like any
	// popup): below it or above it, on its left edge or its right. The camera, the mode pill, Keep as and the like.
	bool BeginHoverPanel(const char* id, float width, bool above, bool alignRight, float gap);
	void EndHoverPanel();

	// How strongly the index-th of count items, newest first, is drawn: the newest at full strength, the oldest at
	// about half, so a list of recent work reads newest to oldest at a glance.
	float AgeFade(std::size_t index, std::size_t count);

	// A chat or other recent item as a small rounded tablet: title, a muted detail at the right (a time), an optional
	// badge; selected is outlined in the accent. fade as in AgeFade. True when clicked.
	bool Tablet(const RedSquirrelTheme& theme, const char* id, const char* title, const char* detail, const char* badge, bool selected,
		float fade);
	// Cards in rows that wrap with the window. Returns the index of the card clicked, or -1.
	int CardGrid(const RedSquirrelTheme& theme, const char* id, const std::vector<GridCard>& cards, float minWidth, ImFont* titleFont = nullptr);

	// A card to pick one of a few choices: a title and a sentence, tinted and outlined when chosen.
	bool ChoiceCard(const RedSquirrelTheme& theme, const char* id, const char* title, const char* text, bool selected, float width);

	// A row of a settings list: the title, one muted line under it, and a switch at the right edge.
	bool SwitchRow(const RedSquirrelTheme& theme, const char* id, const char* title, const char* detail, bool* value, bool enabled = true);

	// A flat card that grows with its content; nothing else to close but EndFlatCard. Cards may sit side by side.
	bool BeginFlatCard(const RedSquirrelTheme& theme, const char* id, float width = 0.0f);
	void EndFlatCard();

	// Text that acts as a link: accent colour, underline and hand cursor on hover. Optional font (code names).
	bool Link(const RedSquirrelTheme& theme, const char* id, const char* text, ImFont* font = nullptr);

	// A page title: the current font, larger (the spec's 20 px over a 14 px body).
	void TitleText(const RedSquirrelTheme& theme, const char* text);

	// Text that wraps at the edge of the window, card or table cell it is in, unless a wrap position is set already.
	// Every sentence in the app goes through these, so nothing runs off a panel; code is drawn by its own views.
	void TextDisabledWrapped(const char* format, ...) IM_FMTARGS(1);
	void TextColoredWrapped(const ImVec4& colour, const char* format, ...) IM_FMTARGS(2);

	// Section heading in the spec's type: 15 px semibold feel, with space above.
	void SectionTitle(const RedSquirrelTheme& theme, const char* text);

	// A thin progress line with a label above it, instead of a filled bar.
	void ThinProgress(const RedSquirrelTheme& theme, float fraction, const char* label);

	// The text size hierarchy (theme metrics fontDisplay..fontMono): every text that is not body text takes one of
	// these instead of its own factor. Sizes are in pixels, relative to the body text in front.
	enum class TextRole { Display, Title, Section, Body, Caption, Code };
	float RoleSize(const RedSquirrelTheme& theme, TextRole role);
	void PushTextRole(const RedSquirrelTheme& theme, TextRole role);   // the current font at the role's size
	void PopTextRole();

	// Text inside a box, for every place that draws text in a fixed size (tiles, chips, cards, rows): measured once
	// (widths are cached), cut at a character boundary with an ellipsis when it does not fit, clipped to the box, and
	// the whole text as a tooltip while the mouse is over a cut one. lines 2 lets a name wrap once at a natural break
	// (space, /, _, ::, -) before it is cut, when the box is tall enough. Nothing is drawn when not even the ellipsis
	// fits. Returns true when the text was cut (or left out).
	enum class TextAlign { Left, Centre, Right };
	struct FittedStyle
	{
		TextAlign align = TextAlign::Left;
		int lines = 1;
		ImFont* font = nullptr;   // the current font when null
		float size = 0.0f;        // the current font size when 0
		bool bold = false;        // drawn twice a hair apart: the body font has no bold weight
		bool tooltip = true;
		bool middle = false;      // centred vertically in the box instead of on its top
	};
	bool DrawFittedText(ImDrawList* drawList, ImVec2 min, ImVec2 max, const std::string& text, ImU32 colour, const FittedStyle& style = {});
	// Plain draw-list text that also reaches ImGui's log buffer (the rsui "expect text"); for canvases that draw labels without a fitting box.
	void DrawLoggedText(ImDrawList* drawList, ImVec2 position, ImU32 colour, const char* text);
	// The same for a text range, and with a font and size (size 0: the font's own; wrapWidth and clip as ImDrawList::AddText).
	void DrawLoggedText(ImDrawList* drawList, ImVec2 position, ImU32 colour, const char* textBegin, const char* textEnd);
	void DrawLoggedText(ImDrawList* drawList, ImFont* font, float size, ImVec2 position, ImU32 colour, const char* textBegin, const char* textEnd = nullptr,
		float wrapWidth = 0.0f, const ImVec4* clip = nullptr);
	// The item variant: a text item at the cursor at most `width` wide (an item, so scripts and the reader find it),
	// cut the same way, with the tooltip. colour null: the text colour.
	bool FittedText(const std::string& text, float width, const ImVec4* colour = nullptr);
	// The same cut without drawing: what DrawFittedText would show on one line of `width`.
	std::string FitToWidth(const std::string& text, float width, ImFont* font = nullptr, float size = 0.0f);
	// A debug count: texts the helper drew wider than their box (it should stay 0). The click-test harness logs it.
	int FittedTextOverflows();
}

#include "CairnPanel.h"

// The DockBuilder API that lays out the default workspace is not part of the
// public header. It is stable and used by ImGui's own examples, but it lives
// here in the .cpp deliberately: nothing a host application includes should
// depend on ImGui internals.
#include "imgui_internal.h"

#include <algorithm>
#include <unordered_set>

#include "CairnMotion.h"
#include "CairnWidgets.h"
#include "CairnGraphView.h"
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace redsquirrel::legacy {
namespace {

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

// Defensive JSON accessors. The backend is trusted but it is also under active
// development on the same machine; a missing or null field should degrade the
// display, never throw out of a draw call and take the frame with it.
std::string JStr(const Json& j, const char* key, const char* fallback = "") {
    if (!j.is_object()) return fallback;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return fallback;
    if (it->is_string()) return it->get<std::string>();
    return it->dump();
}

long long JInt(const Json& j, const char* key, long long fallback = 0) {
    if (!j.is_object()) return fallback;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return fallback;
    if (it->is_number_integer()) return it->get<long long>();
    if (it->is_number_unsigned()) return static_cast<long long>(it->get<unsigned long long>());
    if (it->is_number_float()) return static_cast<long long>(it->get<double>());
    if (it->is_boolean()) return it->get<bool>() ? 1 : 0;
    return fallback;
}

double JDouble(const Json& j, const char* key, double fallback = 0.0) {
    if (!j.is_object()) return fallback;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return fallback;
    if (it->is_number()) return it->get<double>();
    return fallback;
}

// A shared empty object so that `cond ? j["x"] : kEmptyJson` has two lvalue
// arms. With a Json::object() temporary on one arm the conditional yields a
// prvalue, and binding it to a `const Json&` silently deep-copies the whole
// sub-object - once per frame, in the panels that read index status.
const Json& EmptyJson() {
    static const Json kEmpty = Json::object();
    return kEmpty;
}

bool JBool(const Json& j, const char* key, bool fallback = false) {
    if (!j.is_object()) return fallback;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return fallback;
    if (it->is_boolean()) return it->get<bool>();
    if (it->is_number()) return it->get<double>() != 0.0;
    return fallback;
}

// BeginChild's third parameter changed meaning (bool border -> ImGuiChildFlags)
// in ImGui 1.90. A literal 0 is valid for both, which is why every BeginChild
// in this file passes 0 rather than `false` or a named flag.
bool BeginPlainChild(const char* id, const ImVec2& size, ImGuiWindowFlags wflags = 0) {
    return ImGui::BeginChild(id, size, 0, wflags);
}

void EnsureBuf(std::vector<char>& buf, size_t size) {
    if (buf.size() < size) buf.resize(size, '\0');
    if (!buf.empty()) buf.back() = '\0';
}

void SetBuf(std::vector<char>& buf, const std::string& text) {
    EnsureBuf(buf, std::max<size_t>(buf.size(), text.size() + 1));
    std::memcpy(buf.data(), text.c_str(), text.size() + 1);
}

std::string BufStr(const std::vector<char>& buf) {
    if (buf.empty()) return std::string();
    return std::string(buf.data());
}

std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// Muted caption in the small font. Used for every piece of metadata; keeping it
// in one place is what stops captions drifting into body-text weight.
void Caption(const char* text) {
    PushSmall();
    ImGui::PushStyleColor(ImGuiCol_Text, CcaPalette().textMuted);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    PopFontIfPushed();
}

void CaptionStr(const std::string& text) { Caption(text.c_str()); }

// Right-align a string in the current column. Numeric columns (tokens, line
// counts, durations) are far easier to compare when their digits line up.
void TextRightAligned(const std::string& text) {
    const float avail = ImGui::GetContentRegionAvail().x;
    const float w = ImGui::CalcTextSize(text.c_str()).x;
    if (w < avail) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - w));
    ImGui::TextUnformatted(text.c_str());
}

std::string FormatInt(long long v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lld", v);
    return std::string(buf);
}

std::string FormatBytes(long long v) {
    char buf[48];
    if (v < 1024) std::snprintf(buf, sizeof(buf), "%lld B", v);
    else if (v < 1024 * 1024) std::snprintf(buf, sizeof(buf), "%.1f KB", v / 1024.0);
    else std::snprintf(buf, sizeof(buf), "%.1f MB", v / (1024.0 * 1024.0));
    return std::string(buf);
}

std::string FormatMs(double ms) {
    char buf[48];
    if (ms >= 1000.0) std::snprintf(buf, sizeof(buf), "%.2f s", ms / 1000.0);
    else std::snprintf(buf, sizeof(buf), "%.0f ms", ms);
    return std::string(buf);
}

// A status dot drawn as a filled circle plus a label. Deliberately not an emoji
// and not an icon font: a 5px disc in a semantic colour carries the same
// information with no external dependency.
void StatusDot(const ImVec4& colour, const char* label) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    const float r = 4.0f;
    dl->AddCircleFilled(ImVec2(pos.x + r + 1.0f, pos.y + h * 0.5f), r,
                        ImGui::GetColorU32(colour), 16);
    ImGui::Dummy(ImVec2(r * 2.0f + 6.0f, h));
    ImGui::SameLine(0.0f, Metrics::kSpaceXs);
    ImGui::TextUnformatted(label);
}

// Colour for a citation's `source` field. Provenance is the whole point of the
// citation chips, so the four sources are visually distinct - but only `pinned`
// (the one the user controls) gets the accent.
ImVec4 SourceColour(const std::string& source) {
    const Palette& p = CcaPalette();
    if (source == "pinned")    return p.accent;
    if (source == "graph")     return p.add;
    if (source == "neighbour") return p.warn;
    return p.textMuted;   // lexical, and anything the backend adds later
}

}  // namespace

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

CairnPanel::CairnPanel() {
    repo_path_buf_.assign(1024, '\0');
    repo_name_buf_.assign(256, '\0');
    file_filter_buf_.assign(256, '\0');
    goto_line_buf_.assign(32, '\0');
    chat_input_.assign(8192, '\0');
    revise_note_buf_.assign(4096, '\0');
}

CairnPanel::CairnPanel(RedSquirrelBridge* bridge) : client_ref_(bridge) {}

RedSquirrelBridge& CairnPanel::Client() { return client_ref_ ? *client_ref_ : client_; }
const RedSquirrelBridge& CairnPanel::Client() const { return client_ref_ ? *client_ref_ : client_; }

CairnPanel::~CairnPanel() = default;

// ---------------------------------------------------------------------------
// Frame entry point
// ---------------------------------------------------------------------------

void CairnPanel::Draw() {
    // Registered on the first frame: the ImGui context has to exist, and the
    // handler must be in place before ImGui loads the ini or the chrome section
    // is parsed by nobody and silently dropped.
    if (!settings_registered_) {
        settings_registered_ = true;
        RegisterSettingsHandler();
    }
    motion::NewFrame();

    // The theme is applied at the top of the frame rather than at the moment the
    // toggle is clicked, so that a single frame never draws half its widgets in
    // one palette and half in the other.
    if (style_dirty_) {
        ApplyCairnStyle(ImGui::GetStyle(), theme_);
        // ApplyCairnStyle owns WindowRounding and WindowBg, so a host's viewport
        // fixup has to be re-applied here or it is silently undone.
        if (viewports_enabled_ ||
            (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0) {
            ApplyViewportStyleFixup(ImGui::GetStyle());
        }
        style_dirty_ = false;
    }

    if (owns_dockspace_ && owns_menu_bar_) DrawMenuBar();

    if (owns_dockspace_) {
        // The leading ImGuiID parameter was added in ImGui 1.91.0 (19100).
#if defined(IMGUI_VERSION_NUM) && IMGUI_VERSION_NUM >= 19100
        dockspace_id_ = ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(),
                                                     ImGuiDockNodeFlags_PassthruCentralNode);
#else
        dockspace_id_ = ImGui::DockSpaceOverViewport(ImGui::GetMainViewport(),
                                                     ImGuiDockNodeFlags_PassthruCentralNode);
#endif

        // First run only. If an ini file was on disk when the context started,
        // the user has an arrangement of their own and it must be left alone -
        // silently reimposing the shipped layout over someone's saved workspace
        // is worse than not shipping one at all.
        if (!layout_checked_) {
            layout_checked_ = true;
            // Two cases need the shipped layout: a genuinely first run (no ini
            // yet), and an ini in which nothing was ever docked - which is what
            // an upgrade from a build that had no default layout looks like.
            // Both show up here as a dockspace node that is a childless leaf
            // with no windows recorded against it. A saved arrangement restores
            // its node tree before the first frame, so it never matches.
            ImGuiDockNode* node = ImGui::DockBuilderGetNode(dockspace_id_);
            const bool unused = (node == nullptr) ||
                                (!node->IsSplitNode() && node->Windows.Size == 0);
            if (!IniFileExists() || unused) reset_layout_ = true;
        }
        if (reset_layout_) {
            reset_layout_ = false;
            BuildDefaultLayout(dockspace_id_);
        }
    }

    PollAndApplyEvents();

    const double now = ImGui::GetTime();

    // First frame: ask the backend what it knows about. Everything else cascades
    // from these two replies.
    if (first_frame_) {
        first_frame_ = false;
        Client().GetHealth();
        Client().ListRepositories();
        last_health_poll_ = now;
    }

    // Poll the index run while it is running. One second is frequent enough for
    // the counters to feel live and slow enough that it never competes with an
    // in-flight /ask on the single worker thread.
    // The in-flight guard matters: without it, a poll is queued every second
    // even while a 15-minute /ask occupies the single worker thread, and the
    // queue grows without bound.
    if (index_running_ && !repo_id_.empty() && !index_poll_inflight_ &&
        now - last_index_poll_ > 1.0) {
        last_index_poll_ = now;
        index_poll_inflight_ = true;
        Client().GetIndexStatus(repo_id_);
    }

    DrawStatusStrip();
    DrawRepositoryPanel();
    DrawFileTreePanel();
    DrawEdgeRails();
    DrawCodeViewer();
    DrawChatPanel();
    DrawPinnedPanel();
    DrawDiffViewer();
    DrawGraphPanel();
    DrawTracePanel();
    DrawAboutWindow();
    DrawRedSquirrelParts();
}

void CairnPanel::DrawEmbedded() {
    if (!settings_registered_) {
        settings_registered_ = true;
        RegisterSettingsHandler();
    }
    motion::NewFrame();
    if (style_dirty_) {
        ApplyCairnStyle(ImGui::GetStyle(), theme_);
        if (viewports_enabled_ ||
            (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0) {
            ApplyViewportStyleFixup(ImGui::GetStyle());
        }
        style_dirty_ = false;
    }

    PollAndApplyEvents();
    const double now = ImGui::GetTime();
    if (first_frame_) {
        first_frame_ = false;
        Client().GetHealth();
        Client().ListRepositories();
        last_health_poll_ = now;
    }
    if (index_running_ && !repo_id_.empty() && !index_poll_inflight_ &&
        now - last_index_poll_ > 1.0) {
        last_index_poll_ = now;
        index_poll_inflight_ = true;
        Client().GetIndexStatus(repo_id_);
    }

    DrawStatusStrip();
    DrawRepositoryPanel();
    DrawFileTreePanel();
    DrawCodeViewer();
    DrawChatPanel();
    DrawPinnedPanel();
    DrawDiffViewer();
    DrawGraphPanel();
    DrawTracePanel();
    DrawAboutWindow();
    DrawRedSquirrelParts();
}

// ---------------------------------------------------------------------------
// Chrome: menu bar, About, default layout
// ---------------------------------------------------------------------------

bool CairnPanel::IniFileExists() {
    const char* path = ImGui::GetIO().IniFilename;
    if (!path || !*path) return false;   // ini disabled: treat every run as the first
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}


// Read the current column widths back out of the dock tree. Called before a
// collapse, because the rebuild that follows destroys the nodes these come from.
void CairnPanel::CaptureColumnFractions() {
    const ImGuiDockNode* root = ImGui::DockBuilderGetNode(dockspace_id_);
    if (root == nullptr || root->Size.x <= 1.0f) return;
    const float total = root->Size.x;

    float leftW = 0.0f;
    if (left_shown_ && left_node_ != 0) {
        if (const ImGuiDockNode* n = ImGui::DockBuilderGetNode(left_node_)) {
            leftW = n->Size.x;
            if (leftW > 1.0f && leftW < total) left_frac_ = leftW / total;
        }
    }
    if (right_shown_ && right_node_ != 0) {
        if (const ImGuiDockNode* n = ImGui::DockBuilderGetNode(right_node_)) {
            // The right split is taken from what is left after the left column,
            // so its fraction is relative to that remainder, not to the window.
            const float parent = total - leftW;
            if (parent > 1.0f && n->Size.x > 1.0f && n->Size.x < parent)
                right_frac_ = n->Size.x / parent;
        }
    }
}

void CairnPanel::SetLeftShown(bool shown) {
    if (shown == left_shown_) return;
    CaptureColumnFractions();
    left_shown_ = shown;
    show_.repository = shown;
    show_.files      = shown;
    if (!shown) show_.pinned = false;
    // Closing every window in a dock node does not free the node: it keeps the
    // width it was given and the siblings never grow. The space only comes back
    // if the node stops existing, so the layout is rebuilt without it.
    reset_layout_ = true;
}

void CairnPanel::SetRightShown(bool shown) {
    // The right column is not just the Code viewer - Trace, Diff viewer and
    // Backend status are docked below it. Hiding only Code left that node on
    // screen, so "collapse" collapsed one panel and not the column.
    if (!shown && right_shown_) {
        right_saved_trace_    = show_.trace;
        right_saved_proposal_ = show_.proposal;
        right_saved_status_   = show_.status;
    }
    if (shown == right_shown_) { right_shown_ = shown; return; }
    CaptureColumnFractions();
    right_shown_ = shown;
    show_.code = shown;
    reset_layout_ = true;
    if (shown) {
        show_.trace    = right_saved_trace_;
        show_.proposal = right_saved_proposal_;
        show_.status   = right_saved_status_;
    } else {
        show_.trace = show_.proposal = show_.status = false;
    }
}

// A collapsed column leaves nothing behind to click, so the way back has to live
// outside the dockspace entirely. These are two small always-on-top strips
// clamped to the window edges: not docked, not saved to the layout file, and
// present only while their column is hidden - so the control is exactly as
// visible as the problem it solves.
namespace {

// Button tiers. The old theme gave every button the same fill, so "Send
// question" and "Reload" competed equally for attention and neither looked like
// the thing to press. Three tiers, and only ever one primary in view:
//
//   Primary  - filled accent. The action the panel exists for.
//   Ghost    - transparent until hovered. Secondary, and most buttons are this.
//   Semantic - add/remove tinted. Consequences, not preferences.
//
// Each pushes exactly three colours so the callers stay symmetrical.
void PushButtonTier(const ImVec4& base, float rest, float hover, float active,
                    bool tintText, const ImVec4& textCol) {
    ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(base.x, base.y, base.z, rest));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(base.x, base.y, base.z, hover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(base.x, base.y, base.z, active));
    if (tintText) ImGui::PushStyleColor(ImGuiCol_Text, textCol);
}
void PopButtonTier(bool tintText) { ImGui::PopStyleColor(tintText ? 4 : 3); }

struct PrimaryButton {
    explicit PrimaryButton(const Palette& p) {
        PushButtonTier(p.accent, 0.85f, 1.00f, 0.75f, true, ImVec4(0.06f, 0.08f, 0.11f, 1.0f));
    }
    ~PrimaryButton() { PopButtonTier(true); }
};
struct GhostButton {
    explicit GhostButton(const Palette& p) {
        PushButtonTier(p.accent, 0.00f, 0.22f, 0.34f, false, p.text);
    }
    ~GhostButton() { PopButtonTier(false); }
};

}  // namespace

// Three regions, three accents. The hues are close cousins - violet, azure,
// teal - not a colour wheel: neighbouring hues say "different areas of one
// thing", while distant ones say "unrelated apps sharing a window".
//
// The tint in the material is deliberately under 10%. Enough that the eye
// registers the boundary without being able to name the colour, which is the
// whole trick: you should feel the regions, not see paint.
ImVec4 CairnPanel::RegionAccent(Region region) {
    const bool dark = (CurrentTheme() == Theme::Dark);
    switch (region) {
        case Region::Sidebar:  return dark ? ImVec4(0.55f, 0.51f, 0.94f, 1.0f)
                                           : ImVec4(0.36f, 0.32f, 0.78f, 1.0f);
        case Region::Content:  return dark ? ImVec4(0.25f, 0.75f, 0.66f, 1.0f)
                                           : ImVec4(0.10f, 0.52f, 0.46f, 1.0f);
        case Region::Centre:
        default:               return CcaPalette().accent;
    }
}

void CairnPanel::BeginRegionPanel(const char* name, bool* open, Region region) {
    // Navigation sits *behind* content: the sidebar material is recessed towards
    // the ground, the content material raised towards the light. That alone
    // tells you which half you are working in with no border or label doing the
    // job; the hue then says which of the three it is.
    const Palette& p = CcaPalette();
    const bool dark = (CurrentTheme() == Theme::Dark);
    const float depth = (region == Region::Sidebar) ? (dark ? 0.30f : 0.55f)
                                                    : (dark ? 1.00f : 1.00f);
    const ImVec4 accent = RegionAccent(region);
    const float tint = (region == Region::Sidebar) ? 0.085f : 0.055f;

    auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
    ImVec4 base(lerp(p.background.x, p.surface.x, depth),
                lerp(p.background.y, p.surface.y, depth),
                lerp(p.background.z, p.surface.z, depth), 1.0f);
    const ImVec4 material(lerp(base.x, accent.x, tint),
                          lerp(base.y, accent.y, tint),
                          lerp(base.z, accent.z, tint), 1.0f);

    ImGui::PushStyleColor(ImGuiCol_WindowBg, material);
    // The region's own accent drives selection and the focused title bar inside
    // it, so a highlighted row in the tree is violet and one in the code panel
    // is teal - the colour is a location, not decoration.
    ImGui::PushStyleColor(ImGuiCol_Header,        ImVec4(accent.x, accent.y, accent.z, 0.90f));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(accent.x, accent.y, accent.z, 0.18f));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive,  ImVec4(accent.x, accent.y, accent.z, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_TabSelectedOverline, accent);
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive,
                          ImVec4(lerp(material.x, accent.x, 0.22f),
                                 lerp(material.y, accent.y, 0.22f),
                                 lerp(material.z, accent.z, 0.22f), 1.0f));
    ImGui::Begin(name, open);
    ImGui::PopStyleColor(6);
}

void CairnPanel::DrawEdgeRails() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const Palette& p = CcaPalette();
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoMove;

    // Dropped clear of the first row of controls in the panel that now owns
    // the edge - at the top it sat over Chat's "New chat" button.
    const float y = vp->WorkPos.y + ImGui::GetFrameHeightWithSpacing() * 2.5f;

    // Same glyph and metrics as the collapse buttons inside the panels, so the
    // control that hides a column and the one that brings it back read as the
    // same control rather than two different affordances.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(2.0f, 2.0f));

    // One toggle per column, parked on the boundary that column owns: it moves
    // with the splitter, so it is always on the edge it collapses. It cannot
    // live inside a panel - every panel would grow its own copy, and a panel
    // dragged to the other side would carry the wrong one - and on the menu bar
    // it is a menu entry rather than a handle on the thing it affects.
    const auto columnEdge = [&](ImGuiID nodeId, bool shown, bool isLeft) {
        float w = 0.0f;
        if (shown && nodeId != 0) {
            if (const ImGuiDockNode* n = ImGui::DockBuilderGetNode(nodeId)) w = n->Size.x;
        }
        const float btnW = ImGui::CalcTextSize("<|").x +
                           ImGui::GetStyle().FramePadding.x * 2.0f + 6.0f;
        if (isLeft) return vp->WorkPos.x + (shown ? std::max(w - btnW - 2.0f, 0.0f) : 0.0f);
        return vp->WorkPos.x + vp->WorkSize.x - (shown ? w : 0.0f) -
               (shown ? 0.0f : btnW + 4.0f) + (shown ? 2.0f : 0.0f);
    };

    const auto rail = [&](const char* id, float x, const char* glyph,
                          const char* tip, bool leftCol) {
        ImGui::SetNextWindowPos(ImVec2(x, y));
        ImGui::SetNextWindowBgAlpha(0.55f);
        if (ImGui::Begin(id, nullptr, flags)) {
            PushSmall();
            ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
            if (ui::SmallButton(glyph)) {
                if (leftCol) SetLeftShown(!left_shown_);
                else         SetRightShown(!right_shown_);
            }
            ImGui::PopStyleColor();
            PopFontIfPushed();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        }
        ImGui::End();
    };

    // ONLY while the column is collapsed.
    //
    // These were briefly drawn at the column boundary whether or not the column
    // was open, on the theory that a control belongs on the thing it controls.
    // It does - but a floating always-on-top window at that boundary is drawn
    // OVER the panel, and it landed on top of the repository path input. A
    // control that covers the field beside it is worse than one a menu away.
    //
    // Collapsed, the space is empty and the rail is the only thing there, which
    // is the case this was always right for. Expanded, the toggle lives on the
    // toolbar, where it has room of its own.
    if (!left_shown_) {
        rail("##railleft", columnEdge(left_node_, false, true), "|>",
             "Show the left column (Ctrl+B)", true);
    }
    if (!right_shown_) {
        rail("##railright", columnEdge(right_node_, false, false), "<|",
             "Show the right column (Ctrl+J)", false);
    }

    ImGui::PopStyleVar();
}

// Chrome state in the layout file.
//
// The dock arrangement has always survived a restart; the theme, the collapsed
// columns and compact mode did not, so every launch came up in a state the user
// had already changed once. ImGui exposes its ini format to applications for
// exactly this, and using it keeps the whole thing in one file the user can
// delete to get a clean slate - rather than inventing a second settings file
// that the "reset layout" command would then have to know about.
namespace {

CairnPanel* g_settings_owner = nullptr;

struct ChromeState {
    int  theme = 0;
    int  left_shown = 1;
    int  right_shown = 1;
    int  tree_compact = 0;
};
ChromeState g_chrome;

void* ChromeReadOpen(ImGuiContext*, ImGuiSettingsHandler*, const char* name) {
    return (std::strcmp(name, "State") == 0) ? &g_chrome : nullptr;
}

void ChromeReadLine(ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
    ChromeState* st = static_cast<ChromeState*>(entry);
    int value = 0;
    if (std::sscanf(line, "Theme=%d", &value) == 1)       st->theme = value;
    else if (std::sscanf(line, "LeftShown=%d", &value) == 1)  st->left_shown = value;
    else if (std::sscanf(line, "RightShown=%d", &value) == 1) st->right_shown = value;
    else if (std::sscanf(line, "TreeCompact=%d", &value) == 1) st->tree_compact = value;
}

void ChromeApplyAll(ImGuiContext*, ImGuiSettingsHandler*) {
    if (g_settings_owner) g_settings_owner->ApplyChromeSettings();
}

void ChromeWriteAll(ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* buf) {
    if (g_settings_owner) g_settings_owner->CaptureChromeSettings();
    buf->appendf("[%s][State]\n", handler->TypeName);
    buf->appendf("Theme=%d\n", g_chrome.theme);
    buf->appendf("LeftShown=%d\n", g_chrome.left_shown);
    buf->appendf("RightShown=%d\n", g_chrome.right_shown);
    buf->appendf("TreeCompact=%d\n", g_chrome.tree_compact);
    buf->append("\n");
}

}  // namespace

void CairnPanel::RegisterSettingsHandler() {
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (!ctx) return;
    for (const ImGuiSettingsHandler& existing : ctx->SettingsHandlers)
        if (existing.TypeHash == ImHashStr("CairnChrome")) { g_settings_owner = this; return; }

    ImGuiSettingsHandler handler;
    handler.TypeName = "CairnChrome";
    handler.TypeHash = ImHashStr("CairnChrome");
    handler.ReadOpenFn = ChromeReadOpen;
    handler.ReadLineFn = ChromeReadLine;
    handler.ApplyAllFn = ChromeApplyAll;
    handler.WriteAllFn = ChromeWriteAll;
    ctx->SettingsHandlers.push_back(handler);
    g_settings_owner = this;
}

void CairnPanel::CaptureChromeSettings() {
    g_chrome.theme = static_cast<int>(theme_);
    g_chrome.left_shown = left_shown_ ? 1 : 0;
    g_chrome.right_shown = right_shown_ ? 1 : 0;
    g_chrome.tree_compact = tree_compact_ ? 1 : 0;
}

void CairnPanel::ApplyChromeSettings() {
    if (g_chrome.theme >= 0 && g_chrome.theme < kThemeCount) {
        theme_ = static_cast<Theme>(g_chrome.theme);
        style_dirty_ = true;
    }
    // Column state is applied directly rather than through SetLeftShown(), which
    // would queue a layout rebuild and discard the dock arrangement the ini has
    // just finished restoring.
    left_shown_  = g_chrome.left_shown != 0;
    right_shown_ = g_chrome.right_shown != 0;
    tree_compact_ = g_chrome.tree_compact != 0;
    show_.repository = show_.files = left_shown_;
    if (!left_shown_) show_.pinned = false;
    show_.code = right_shown_;
}

void CairnPanel::DrawMenuBar() {
    const Palette& p = CcaPalette();

    // Handled before the bar is built so the shortcut works whatever has focus,
    // except while a text box is capturing keys.
    if (!ImGui::GetIO().WantCaptureKeyboard) {
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_B)) SetLeftShown(!left_shown_);
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_J)) SetRightShown(!right_shown_);
    }

    if (!ImGui::BeginMainMenuBar()) return;

    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open repository...")) {
            show_.repository  = true;
            focus_repository_ = true;
        }
        ImGui::Separator();
        const bool canIndex = !repo_id_.empty() && !index_running_;
        if (ImGui::MenuItem("Index changed files", nullptr, false, canIndex)) StartIndexing(false);
        if (ImGui::MenuItem("Full reindex", nullptr, false, canIndex)) StartIndexing(true);
        if (ImGui::MenuItem("Refresh index status", nullptr, false, !repo_id_.empty())) {
            Client().GetIndexStatus(repo_id_);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("New chat", nullptr, false, !repo_id_.empty())) StartNewChat();
        ImGui::Separator();
        if (ImGui::MenuItem("Exit", "Alt+F4")) quit_requested_ = true;
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("RedSquirrel")) {
        if (ImGui::MenuItem("Settings...") && red_squirrel_settings_) red_squirrel_settings_->Open();
        ImGui::MenuItem("Chat", nullptr, &show_red_squirrel_chat_);
        ImGui::Separator();
        const bool canUndo = red_squirrel_chat_ && red_squirrel_chat_->CanUndo();
        if (ImGui::MenuItem("Undo last step", "Ctrl+Z", false, canUndo)) red_squirrel_chat_->Undo();
        if (ImGui::MenuItem("Redo step", "Ctrl+Y", false, canUndo)) red_squirrel_chat_->Redo();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Backend status",  nullptr, &show_.status);
        ImGui::MenuItem("Repository",      nullptr, &show_.repository);
        ImGui::MenuItem("Source tree",     nullptr, &show_.files);
        ImGui::MenuItem("Code",            nullptr, &show_.code);
        ImGui::MenuItem("Chat",            nullptr, &show_.chat);
        ImGui::MenuItem("Pinned context",  nullptr, &show_.pinned);
        ImGui::MenuItem("Diff viewer", nullptr, &show_.proposal);
        ImGui::MenuItem("Trace",           nullptr, &show_.trace);
        ImGui::MenuItem("Graph",           nullptr, &show_.graph);
        ImGui::Separator();
        if (ImGui::MenuItem("Show all panels")) show_ = PanelVisibility();
        ImGui::Separator();
        if (ImGui::BeginMenu("Theme")) {
            for (int i = 0; i < kThemeCount; ++i) {
                const Theme candidate = static_cast<Theme>(i);
                if (ImGui::MenuItem(ThemeName(candidate), nullptr, theme_ == candidate)) {
                    theme_ = candidate;
                    style_dirty_ = true;
                    ImGui::MarkIniSettingsDirty();
                }
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        ImGui::MenuItem("Selectable text in code viewer", nullptr, &code_selectable_);
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Window")) {
        if (ImGui::MenuItem("Restore original window arrangement")) {
            // A reset has to undo everything that moved, not just the docking.
            // Collapsed columns and dragged splitter widths are both remembered
            // outside the dock tree, so rebuilding without clearing them put the
            // panels back and left the window still collapsed at the width you
            // had dragged it to - which does not look like a reset at all.
            show_        = PanelVisibility();
            left_shown_  = true;
            right_shown_ = true;
            left_frac_   = 0.19f;
            right_frac_  = 0.46f;
            right_saved_trace_ = right_saved_proposal_ = right_saved_status_ = false;
            tree_compact_ = false;
            reset_layout_ = true;
            SetStatus("Window arrangement restored to the original.", false);
        }
        if (ImGui::MenuItem("Save layout now")) {
            const char* path = ImGui::GetIO().IniFilename;
            if (path && *path) {
                ImGui::SaveIniSettingsToDisk(path);
                SetStatus(std::string("Layout saved to ") + path, false);
            } else {
                SetStatus("This host has ini persistence turned off, so there is "
                          "nowhere to save the layout.", true);
            }
        }
        ImGui::Separator();
        // ImGui writes the ini a few seconds after any change by default. Say so
        // rather than letting people wonder whether Save was needed at all.
        ImGui::BeginDisabled(true);
        ImGui::MenuItem("(the layout is also saved automatically)");
        ImGui::EndDisabled();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("Check backend now")) {
            health_pending_ = true;
            Client().GetHealth();
            last_health_poll_ = ImGui::GetTime();
        }
        if (ImGui::MenuItem("About Cairn...")) about_open_ = true;
        ImGui::EndMenu();
    }

    // Right-aligned health. Three lamps, not one sentence: "backend degraded"
    // tells you something is wrong but not which half, and the two halves fail
    // for completely different reasons - one means the model is not loaded, the
    // other means the index is unreachable. Short names because this is a
    // tell-tale, not documentation: DB, not "sqlite storage layer".
    //
    // Red is reserved for actually broken. A lamp is never red because a poll is
    // still in flight, or the first red you ever see will be one that was not.
    {
        struct Lamp { const char* name; bool ok; bool known; const char* why; };
        const bool reachable = health_error_.empty() && !health_pending_;
        const std::string modelErr = JStr(health_, "model_error");
        const std::string graphErr  = JStr(health_, "graph_error");

        const Lamp lamps[3] = {
            {"DB",    JBool(health_, "sqlite", false), reachable, ""},
            {"MODEL", JBool(health_, "model", false), reachable, modelErr.c_str()},
            {"GRAPH", JBool(health_, "graph",  false), reachable, graphErr.c_str()},
        };

        const float dotW    = ImGui::GetFontSize() * 0.45f;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        // Measured with the button's own frame padding and a trailing margin.
        // Without them the block was ~20px short and the Refresh button was
        // clipped by the window edge on every window size.
        float width = ImGui::CalcTextSize("Refresh").x
                    + ImGui::GetStyle().FramePadding.x * 2.0f
                    + spacing * 3.0f + Metrics::kSpaceLg * 1.5f;
        for (const Lamp& l : lamps)
            width += ImGui::CalcTextSize(l.name).x + dotW * 2.0f + spacing * 1.5f;

        const float x = ImGui::GetWindowWidth() - width;
        if (x > ImGui::GetCursorPosX()) {
            ImGui::SetCursorPosX(x);
            for (const Lamp& l : lamps) {
                const ImVec4 col = !l.known ? p.warn : (l.ok ? p.add : p.remove);
                ImGui::PushStyleColor(ImGuiCol_Text, col);
                ImGui::TextUnformatted("*");
                ImGui::PopStyleColor();
                ImGui::SameLine(0.0f, spacing * 0.4f);
                ImGui::PushStyleColor(ImGuiCol_Text, l.known && !l.ok ? p.remove : p.textMuted);
                ImGui::TextUnformatted(l.name);
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) {
                    if (!l.known) {
                        ImGui::SetTooltip("%s", health_pending_ ? "checking..."
                                                                : health_error_.c_str());
                    } else if (l.ok) {
                        ImGui::SetTooltip("%s: ok", l.name);
                    } else {
                        ImGui::SetTooltip("%s: FAILED\n%s", l.name,
                                          (l.why && *l.why) ? l.why : "no detail reported");
                    }
                }
                ImGui::SameLine(0.0f, spacing);
            }
            if (ui::SmallButton("Refresh")) {
                Client().GetHealth();
                health_pending_ = true;
                last_health_poll_ = ImGui::GetTime();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Re-check the backend now");
        }
    }

    // A hairline under the bar, graded through the three region accents in the
    // order the regions appear across the window. It is the only place all three
    // are seen together, so it doubles as the key: the colour above your sidebar
    // is the colour inside it.
    {
        const ImVec2 mn = ImGui::GetWindowPos();
        const float w = ImGui::GetWindowWidth();
        const float yb = mn.y + ImGui::GetWindowHeight() - 1.0f;
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const ImVec4 a0 = RegionAccent(Region::Sidebar);
        const ImVec4 a1 = RegionAccent(Region::Centre);
        const ImVec4 a2 = RegionAccent(Region::Content);
        const ImU32 c0 = ImGui::GetColorU32(ImVec4(a0.x, a0.y, a0.z, 0.85f));
        const ImU32 c1 = ImGui::GetColorU32(ImVec4(a1.x, a1.y, a1.z, 0.85f));
        const ImU32 c2 = ImGui::GetColorU32(ImVec4(a2.x, a2.y, a2.z, 0.85f));
        dl->AddRectFilledMultiColor(ImVec2(mn.x, yb), ImVec2(mn.x + w * 0.5f, yb + 1.5f),
                                    c0, c1, c1, c0);
        dl->AddRectFilledMultiColor(ImVec2(mn.x + w * 0.5f, yb), ImVec2(mn.x + w, yb + 1.5f),
                                    c1, c2, c2, c1);
    }

    ImGui::EndMainMenuBar();
}

void CairnPanel::DrawAboutWindow() {
    if (!about_open_) return;

    ImGui::SetNextWindowSize(ImVec2(460.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::Begin("About Cairn", &about_open_,
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        PushUi();
        ImGui::TextUnformatted("Cairn");
        PopFontIfPushed();
        ImGui::PushTextWrapPos(0.0f);
        Caption("Local C++ code analysis. Source, index, graph and model all stay "
                "on this machine; nothing is sent anywhere.");
        ImGui::PopTextWrapPos();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        PushMono();
        ImGui::Text("backend    %s", Client().BaseUrl().c_str());
        ImGui::Text("dear imgui %s", IMGUI_VERSION);
        if (!health_.is_null()) {
            const std::string model = JStr(health_, "model", "(none reported)");
            ImGui::Text("model      %s", model.c_str());
        }
        PopFontIfPushed();

        ImGui::Spacing();
        if (ui::Button("Close", ui::Tier::Ghost)) about_open_ = false;
    }
    ImGui::End();
}

void CairnPanel::BuildDefaultLayout(ImGuiID rootId) {
    if (rootId == 0) return;

    ImGuiViewport* vp = ImGui::GetMainViewport();

    ImGui::DockBuilderRemoveNode(rootId);
    ImGui::DockBuilderAddNode(rootId, ImGuiDockNodeFlags_DockSpace |
                                          ImGuiDockNodeFlags_PassthruCentralNode);
    ImGui::DockBuilderSetNodeSize(rootId, vp->WorkSize);

    // Left to right: what you are looking through, what you are asking, and what
    // you are looking at. Chat sits between the tree and the code rather than off
    // in a corner, because it is half the reason the window is open. Everything
    // secondary - the two setup panels, and the evidence for an answer - is
    // tabbed away at the bottom of its column.
    // Chat is deliberately the CENTRAL node. ImGui keeps a central node's area
    // reserved even when every window in it is closed, so whatever sits there
    // cannot be collapsed - hiding it leaves a hole rather than giving the space
    // back. Code used to live here, which is why collapsing the right column
    // hid the panel but not the column. Chat is the one thing that should never
    // collapse, so it is the right occupant.
    ImGuiID centre = rootId;
    ImGuiID left = 0, leftBottom = 0, right = 0, bottom = 0;
    if (left_shown_) {
        left = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Left, left_frac_, nullptr, &centre);
        leftBottom = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.33f, nullptr, &left);
    }
    if (right_shown_) {
        right = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right, right_frac_, nullptr, &centre);
        bottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.34f, nullptr, &right);
    }
    left_node_  = left_shown_  ? left  : 0;
    right_node_ = right_shown_ ? right : 0;

    ImGuiID chat = centre;
    // A collapsed column contributes no node, so its windows have nowhere to go
    // and Chat simply owns the width. They are re-docked when it comes back.
    if (!left_shown_)  { left = chat; leftBottom = chat; }
    if (!right_shown_) { right = chat; bottom = chat; }

    // Order within a node is tab order, so the first one listed is the tab that
    // comes up.
    ImGui::DockBuilderDockWindow("Repository",      left);
    ImGui::DockBuilderDockWindow("Source tree",     left);
    ImGui::DockBuilderDockWindow("Pinned context",  leftBottom);
    ImGui::DockBuilderDockWindow("Backend status",  bottom);
    ImGui::DockBuilderDockWindow("Chat",            chat);
    ImGui::DockBuilderDockWindow("Code",            right);
    // Docked but not shown at boot: they keep a home to return to, so opening
    // one from the Window menu puts it where it belongs instead of floating.
    ImGui::DockBuilderDockWindow("Graph",           bottom);
    ImGui::DockBuilderDockWindow("Trace",           bottom);
    ImGui::DockBuilderDockWindow("Diff viewer",     bottom);

    ImGui::DockBuilderFinish(rootId);
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------

void CairnPanel::PollAndApplyEvents() {
    // One drain per frame. PollEvents() swaps the worker's vector out under its
    // mutex, so everything below runs lock-free on the UI thread.
    std::vector<Event> events = Client().PollEvents();
    for (const Event& ev : events) {
        if (red_squirrel_settings_) red_squirrel_settings_->OnEvent(ev);
        if (red_squirrel_chat_) red_squirrel_chat_->OnEvent(ev);
        HandleEvent(ev);
    }
}

void CairnPanel::DrawRedSquirrelParts() {
    if (!red_squirrel_settings_) {
        red_squirrel_theme_ = std::make_unique<GUI_RedSquirrelThemeRuntime>("ui.toml");
        red_squirrel_settings_ = std::make_unique<GUI_RedSquirrelSettings>(Client());
        red_squirrel_settings_->Start();
        red_squirrel_chat_ = std::make_unique<GUI_RedSquirrelChat>(Client(), *red_squirrel_settings_);
    }
    red_squirrel_theme_->Refresh();
    red_squirrel_settings_->Draw(red_squirrel_theme_->Current());
    red_squirrel_chat_->SetRepository(repo_id_);
    if (show_red_squirrel_chat_)
        red_squirrel_chat_->Draw(red_squirrel_theme_->Current());
}

void CairnPanel::HandleEvent(const Event& ev) {
    switch (ev.type) {
        case EventType::Health: {
            health_pending_ = false;
            health_ok_ = ev.ok && JBool(ev.payload, "ok", false);
            if (ev.ok) {
                health_ = ev.payload;
                health_error_.clear();
            } else {
                health_ = Json::object();
                health_error_ = ev.error;
            }
            break;
        }

        case EventType::ListRepositories: {
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            repos_.clear();
            if (ev.payload.is_array()) {
                for (const Json& r : ev.payload) {
                    RepoInfo info;
                    info.id        = JStr(r, "id");
                    info.name      = JStr(r, "name");
                    info.root_path = JStr(r, "root_path");
                    if (info.name.empty()) info.name = info.root_path;
                    repos_.push_back(info);
                }
            }
            // Auto-select so that a restart lands the user back on something
            // useful, which is also what makes the pending-approval recovery
            // below fire without any interaction. It has to be announced: a tree
            // that fills itself before you have opened anything reads as a bug,
            // and a suspended change reappearing without explanation reads worse.
            if (repo_id_.empty() && !repos_.empty()) {
                const RepoInfo& first = repos_.front();
                SelectRepository(first.id);
                const std::string shown = first.name.empty() ? first.root_path : first.name;
                SetStatus("Reopened " + shown + " from your last session. "
                          "File > Open repository... to switch.", false);
            }
            break;
        }

        case EventType::OpenRepository: {
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            const std::string id = JStr(ev.payload, "id");
            SetStatus("Opened " + JStr(ev.payload, "root_path", ev.ctxStr.c_str()), false);
            Client().ListRepositories();
            if (!id.empty()) SelectRepository(id);
            break;
        }

        case EventType::StartIndex: {
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            index_running_ = true;
            last_index_poll_ = -1.0;
            SetStatus("Indexing started.", false);
            break;
        }

        case EventType::IndexStatus: {
            index_poll_inflight_ = false;
            if (!ev.ok) {
                index_running_ = false;
                SetStatus(ev.error, true);
                break;
            }
            index_status_ = ev.payload;
            const bool wasRunning = index_running_;
            index_running_ = JBool(ev.payload, "running", false);
            if (wasRunning && !index_running_) {
                // Index finished: refresh the file list so the tree reflects it.
                const Json& run = ev.payload.contains("run") ? ev.payload["run"] : EmptyJson();
                const std::string st = JStr(run, "status", "finished");
                const std::string err = JStr(run, "error");
                if (!err.empty()) {
                    SetStatus("Indexing stopped: " + err, true);
                } else {
                    SetStatus("Indexing " + st + ". " +
                              FormatInt(JInt(run, "symbols_written")) + " symbols, " +
                              FormatInt(JInt(run, "edges_written")) + " edges.", false);
                }
                if (!repo_id_.empty()) {
                    files_loading_ = true;
                    Client().ListFiles(repo_id_, BufStr(file_filter_buf_), 20000);
                }
            }
            break;
        }

        case EventType::FileList: {
            files_loading_ = false;
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            files_.clear();
            if (ev.payload.is_array()) {
                for (const Json& f : ev.payload) {
                    FileEntry e;
                    e.rel_path     = JStr(f, "rel_path");
                    e.language     = JStr(f, "language");
                    e.size_bytes   = JInt(f, "size_bytes");
                    e.parse_status = JStr(f, "parse_status");
                    if (!e.rel_path.empty()) files_.push_back(e);
                }
            }
            RebuildFileTree();
            break;
        }

        case EventType::FileContent: {
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            code_path_        = JStr(ev.payload, "rel_path", ev.ctxStr.c_str());
            code_text_        = JStr(ev.payload, "text");
            code_total_lines_ = JInt(ev.payload, "total_lines");
            code_start_line_  = JInt(ev.payload, "start_line", 1);
            code_truncated_   = JBool(ev.payload, "truncated", false);
            code_lines_       = SplitLines(code_text_);
            code_in_block_.assign(code_lines_.size(), 0);
            {
                bool inBlock = false;
                for (size_t li = 0; li < code_lines_.size(); ++li) {
                    code_in_block_[li] = inBlock ? 1 : 0;
                    const std::string& l = code_lines_[li];
                    for (size_t ci = 0; ci + 1 < l.size(); ++ci) {
                        if (!inBlock && l[ci] == '/' && l[ci + 1] == '/') break;
                        if (!inBlock && l[ci] == '/' && l[ci + 1] == '*') { inBlock = true; ++ci; }
                        else if (inBlock && l[ci] == '*' && l[ci + 1] == '/') { inBlock = false; ++ci; }
                    }
                }
            }

            // Writable copy for InputTextMultiline. ImGui wants a char*, and it
            // must genuinely be writable storage even under ReadOnly.
            code_buf_.assign(code_text_.begin(), code_text_.end());
            code_buf_.push_back('\0');

            // Very large files fall back to the clipper renderer: ImGui's
            // InputTextMultiline has to keep the whole buffer laid out, and past
            // roughly fifteen thousand lines that becomes the frame budget.
            // Recomputed per file rather than latched off, so opening one huge
            // file does not cost every later file its copy/paste.
            code_selectable_ = (code_lines_.size() <= 15000);

            if (pending_jump_line_ > 0) {
                scroll_to_line_ = pending_jump_line_;
                highlight_line_ = pending_jump_line_;
                pending_jump_line_ = -1;
            }
            if (!repo_id_.empty() && !code_path_.empty()) Client().GetOutline(repo_id_, code_path_);
            break;
        }

        case EventType::FileOutline: {
            outline_.clear();
            if (!ev.ok) break;   // an outline is a nicety; do not shout about it
            if (ev.payload.is_array()) {
                for (const Json& s : ev.payload) outline_.push_back(s);
            }
            break;
        }

        case EventType::ListConversations: {
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            conversations_.clear();
            if (ev.payload.is_array()) {
                for (const Json& c : ev.payload) {
                    ConversationInfo info;
                    info.id    = JStr(c, "id");
                    info.title = JStr(c, "title");
                    if (info.title.empty()) info.title = info.id;
                    if (!info.id.empty()) conversations_.push_back(info);
                }
            }
            if (conversation_id_.empty() && !awaiting_new_chat_ && !conversations_.empty()) {
                SelectConversation(conversations_.front().id);
            }
            break;
        }

        case EventType::NewConversation: {
            if (!ev.ok) {
                asking_ = false;
                pending_question_.clear();
                SetStatus(ev.error, true);
                break;
            }
            const std::string id = JStr(ev.payload, "id");
            if (!repo_id_.empty()) Client().ListConversations(repo_id_);
            if (id.empty()) {
                asking_ = false;
                pending_question_.clear();
                break;
            }
            awaiting_new_chat_ = false;

            if (!pending_question_.empty()) {
                // Deferred creation. The transcript already shows the question
                // and a conversation one millisecond old has nothing to reload,
                // so skip SelectConversation - it would clear the message we
                // just optimistically added - and go straight to asking.
                const std::string q = pending_question_;
                pending_question_.clear();
                conversation_id_ = id;
                pins_.clear();
                pending_ = PendingApproval();
                proposal_files_.clear();
                proposal_id_.clear();
                asking_ = true;
                ask_stage_ = "Sending";
                Client().Ask(conversation_id_, q);
            } else {
                SelectConversation(id);
            }
            break;
        }

        case EventType::Messages: {
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            if (ev.ctxStr != conversation_id_) break;   // stale reply, user moved on
            messages_.clear();
            if (ev.payload.is_array()) {
                for (const Json& m : ev.payload) {
                    ChatMessage cm;
                    cm.role    = JStr(m, "role", "assistant");
                    cm.content = JStr(m, "content");
                    cm.intent  = JStr(m, "intent");
                    cm.trace_id = JStr(m, "trace_id");
                    cm.proposal_id = JStr(m, "proposal_id");
                    cm.context_tokens = m.contains("context_tokens") ? JInt(m, "context_tokens", -1) : -1;
                    cm.dropped_chunks = m.contains("dropped_chunks") ? JInt(m, "dropped_chunks", -1) : -1;
                    if (m.is_object() && m.contains("citations") && m["citations"].is_array()) {
                        for (const Json& c : m["citations"]) {
                            Citation cit;
                            cit.rel_path    = JStr(c, "rel_path");
                            cit.start_line  = static_cast<int>(JInt(c, "start_line"));
                            cit.end_line    = static_cast<int>(JInt(c, "end_line"));
                            cit.symbol_name = JStr(c, "symbol_name");
                            cit.source      = JStr(c, "source", "lexical");
                            cm.citations.push_back(cit);
                        }
                    }
                    messages_.push_back(cm);
                }
            }
            scroll_chat_to_bottom_ = true;
            break;
        }

        case EventType::AskStage: {
            if (ev.ctxStr != conversation_id_) break;   // a stale run
            ask_stage_ = ev.text;
            break;
        }

        case EventType::AskToken: {
            if (ev.ctxStr != conversation_id_) break;
            if (streaming_index_ < 0) {
                // First token. Open a message for the answer to accumulate in.
                ChatMessage cm;
                cm.role      = "assistant";
                cm.streaming = true;
                messages_.push_back(cm);
                streaming_index_ = static_cast<int>(messages_.size()) - 1;
            }
            if (streaming_index_ < static_cast<int>(messages_.size())) {
                messages_[static_cast<size_t>(streaming_index_)].content += ev.text;
                scroll_chat_to_bottom_ = true;
            }
            break;
        }

        case EventType::Ask:
        case EventType::Resume: {
            asking_ = false;
            ask_stage_.clear();
            ask_started_ = -1.0;
            if (!ev.ok) {
                // A partial answer is evidence, not litter: it often shows how
                // far the run got. Keep it, and add the failure beneath it.
                if (streaming_index_ >= 0 && streaming_index_ < static_cast<int>(messages_.size())) {
                    ChatMessage& partial = messages_[static_cast<size_t>(streaming_index_)];
                    partial.streaming = false;
                    if (partial.content.empty()) messages_.erase(messages_.begin() + streaming_index_);
                }
                streaming_index_ = -1;
                ChatMessage err;
                err.role = "assistant";
                err.is_error = true;
                err.content = ev.error;
                messages_.push_back(err);
                scroll_chat_to_bottom_ = true;
                SetStatus(ev.error, true);
                break;
            }

            const std::string status = JStr(ev.payload, "status");
            if (status == "awaiting_approval") {
                const Json& itr = ev.payload.contains("interrupt") ? ev.payload["interrupt"]
                                                                  : EmptyJson();
                pending_ = PendingApproval();
                // The diff is only worth screen space while it is a question.
                // It opens itself when one arrives and closes when it is
                // answered, so it is not a panel you have to remember to find -
                // which is exactly how the first GUI interrupt went unnoticed.
                show_.proposal          = true;
                right_shown_            = true;
                pending_.active         = true;
                pending_.proposal_id    = JStr(itr, "proposal_id");
                pending_.rel_path       = JStr(itr, "rel_path");
                pending_.revision_count = JInt(itr, "revision_count");
                if (itr.is_object() && itr.contains("diff")) {
                    const Json& d = itr["diff"];
                    pending_.unified       = JStr(d, "unified");
                    pending_.lines_added   = JInt(d, "lines_added");
                    pending_.lines_removed = JInt(d, "lines_removed");
                }
                if (itr.is_object() && itr.contains("options") && itr["options"].is_array()) {
                    for (const Json& o : itr["options"]) {
                        if (o.is_string()) pending_.options.push_back(o.get<std::string>());
                    }
                }
                if (pending_.options.empty()) {
                    pending_.options = {"approve", "reject", "revise"};
                }
                if (streaming_index_ >= 0 && streaming_index_ < static_cast<int>(messages_.size())) {
                    ChatMessage& partial = messages_[static_cast<size_t>(streaming_index_)];
                    partial.streaming = false;
                    if (partial.content.empty()) messages_.erase(messages_.begin() + streaming_index_);
                }
                streaming_index_ = -1;
                if (!pending_.proposal_id.empty()) Client().GetProposal(pending_.proposal_id);
                SetStatus("A change is waiting for your decision in Proposed change.", false);
            } else {
                pending_ = PendingApproval();   // the run resumed and completed
                ChatMessage cm;
                cm.role    = "assistant";
                cm.content = JStr(ev.payload, "answer");
                cm.intent  = JStr(ev.payload, "intent");
                cm.trace_id = JStr(ev.payload, "trace_id");
                cm.proposal_id = JStr(ev.payload, "proposal_id");
                cm.context_tokens = JInt(ev.payload, "context_tokens", -1);
                cm.dropped_chunks = JInt(ev.payload, "dropped_chunks", -1);
                if (ev.payload.contains("citations") && ev.payload["citations"].is_array()) {
                    for (const Json& c : ev.payload["citations"]) {
                        Citation cit;
                        cit.rel_path    = JStr(c, "rel_path");
                        cit.start_line  = static_cast<int>(JInt(c, "start_line"));
                        cit.end_line    = static_cast<int>(JInt(c, "end_line"));
                        cit.symbol_name = JStr(c, "symbol_name");
                        cit.source      = JStr(c, "source", "lexical");
                        cm.citations.push_back(cit);
                    }
                }
                // Replace rather than append when the answer was streamed. The
                // terminal event carries the text the backend actually saved,
                // and the server is allowed to drop progress events under load -
                // so trusting the accumulated tokens would let the panel display
                // an answer with holes in it that nothing else has.
                if (streaming_index_ >= 0 && streaming_index_ < static_cast<int>(messages_.size())) {
                    if (cm.content.empty()) {
                        cm.content = messages_[static_cast<size_t>(streaming_index_)].content;
                    }
                    messages_[static_cast<size_t>(streaming_index_)] = cm;
                } else {
                    messages_.push_back(cm);
                }
                streaming_index_ = -1;
                scroll_chat_to_bottom_ = true;
                if (!cm.trace_id.empty()) {
                    trace_id_ = cm.trace_id;
                    Client().GetTrace(trace_id_);
                }
                if (ev.type == EventType::Resume) {
                    SetStatus("Decision applied.", false);
                    // Re-fetch so the panel shows the proposal's new server-side
                    // status (applied / rejected) rather than the stale one.
                    if (!proposal_id_.empty()) Client().GetProposal(proposal_id_);
                }
            }
            break;
        }

        case EventType::Pending: {
            if (!ev.ok) {
                // A 404 here just means nothing is suspended. Do not turn that
                // into a scary banner.
                pending_ = PendingApproval();
                break;
            }
            if (ev.ctxStr != conversation_id_) break;

            // The endpoint may answer either with the interrupt envelope or with
            // a bare object; accept both shapes.
            Json itr = ev.payload;
            if (itr.is_object() && itr.contains("interrupt")) itr = itr["interrupt"];

            const std::string proposalId = JStr(itr, "proposal_id");
            const bool hasPending = JBool(ev.payload, "pending", !proposalId.empty());
            if (!hasPending || proposalId.empty()) {
                pending_ = PendingApproval();
                break;
            }

            pending_ = PendingApproval();
            pending_.active         = true;
            pending_.proposal_id    = proposalId;
            // A run is suspended waiting on this. It must not be behind a tab.
            show_.proposal  = true;
            focus_proposal_ = true;
            pending_.rel_path       = JStr(itr, "rel_path");
            pending_.revision_count = JInt(itr, "revision_count");
            if (itr.contains("diff")) {
                const Json& d = itr["diff"];
                pending_.unified       = JStr(d, "unified");
                pending_.lines_added   = JInt(d, "lines_added");
                pending_.lines_removed = JInt(d, "lines_removed");
            }
            if (itr.contains("options") && itr["options"].is_array()) {
                for (const Json& o : itr["options"]) {
                    if (o.is_string()) pending_.options.push_back(o.get<std::string>());
                }
            }
            if (pending_.options.empty()) pending_.options = {"approve", "reject", "revise"};
            Client().GetProposal(pending_.proposal_id);
            SetStatus("This conversation has a change still waiting for a decision.", false);
            break;
        }

        case EventType::PinList: {
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            if (ev.ctxStr != conversation_id_) break;
            pins_.clear();
            if (ev.payload.is_array()) {
                for (const Json& p : ev.payload) {
                    if (p.is_string()) pins_.push_back(p.get<std::string>());
                    else pins_.push_back(JStr(p, "rel_path"));
                }
            }
            pins_.erase(std::remove(pins_.begin(), pins_.end(), std::string()), pins_.end());
            // A panel listing nothing is just a tab in the way. It arrives with
            // the first pin and leaves with the last, so its presence is itself
            // the answer to "is anything pinned".
            show_.pinned = !pins_.empty();
            break;
        }

        case EventType::PinAdd:
        case EventType::PinRemove: {
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            if (!conversation_id_.empty()) Client().ListPins(conversation_id_);
            break;
        }

        case EventType::Proposal: {
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            proposal_id_        = JStr(ev.payload, "id", ev.ctxStr.c_str());
            proposal_status_    = JStr(ev.payload, "status");
            proposal_summary_   = JStr(ev.payload, "summary");
            proposal_rationale_ = JStr(ev.payload, "rationale");
            proposal_files_.clear();
            proposal_file_index_ = 0;

            if (ev.payload.contains("files") && ev.payload["files"].is_array()) {
                for (const Json& f : ev.payload["files"]) {
                    ProposalFile pf;
                    pf.rel_path      = JStr(f, "rel_path");
                    pf.original_text = JStr(f, "original_text");
                    pf.proposed_text = JStr(f, "proposed_text");
                    proposal_files_.push_back(std::move(pf));
                }
            }
            // The unified diff is used only for the summary counts. Layout comes
            // from aligning the two texts ourselves, because a unified hunk
            // gives you no way to place unchanged context side by side.
            if (ev.payload.contains("diffs") && ev.payload["diffs"].is_array()) {
                for (const Json& d : ev.payload["diffs"]) {
                    const std::string rp = JStr(d, "rel_path");
                    for (ProposalFile& pf : proposal_files_) {
                        if (pf.rel_path != rp) continue;
                        pf.lines_added   = JInt(d, "lines_added");
                        pf.lines_removed = JInt(d, "lines_removed");
                    }
                }
            }
            for (ProposalFile& pf : proposal_files_) AlignDiff(pf);
            break;
        }

        case EventType::Trace: {
            if (!ev.ok) { SetStatus(ev.error, true); break; }
            trace_question_       = JStr(ev.payload, "question");
            trace_intent_         = JStr(ev.payload, "intent");
            trace_status_         = JStr(ev.payload, "status");
            trace_context_tokens_ = JInt(ev.payload, "context_tokens", -1);
            trace_steps_.clear();
            trace_selected_ = -1;
            if (ev.payload.contains("steps") && ev.payload["steps"].is_array()) {
                for (const Json& s : ev.payload["steps"]) {
                    TraceStep st;
                    st.seq         = JInt(s, "seq");
                    st.kind        = JStr(s, "kind");
                    st.name        = JStr(s, "name");
                    st.duration_ms = JDouble(s, "duration_ms");
                    st.input_json  = JStr(s, "input_json");
                    st.output_json = JStr(s, "output_json");
                    st.error       = JStr(s, "error");
                    trace_steps_.push_back(std::move(st));
                }
            }
            break;
        }

        case EventType::GraphQueries: {
            graph_queries_.clear();
            if (!ev.ok) { graph_error_ = ev.error; break; }
            graph_error_.clear();
            if (ev.payload.is_array()) {
                for (const Json& q : ev.payload) {
                    if (q.is_string()) graph_queries_.push_back(q.get<std::string>());
                    else graph_queries_.push_back(JStr(q, "name"));
                }
            }
            graph_queries_.erase(
                std::remove(graph_queries_.begin(), graph_queries_.end(), std::string()),
                graph_queries_.end());
            // Clamp, don't just default: switching repositories can leave the
            // old index pointing past the end of a shorter query list.
            if (graph_queries_.empty()) {
                graph_query_index_ = -1;
            } else if (graph_query_index_ < 0 ||
                       graph_query_index_ >= static_cast<int>(graph_queries_.size())) {
                graph_query_index_ = 0;
            }
            break;
        }

        case EventType::GraphQuery: {
            if (!ev.ok) { graph_error_ = ev.error; graph_result_ = Json(); break; }
            graph_error_.clear();
            graph_result_ = ev.payload;
            BuildGraphView(ev.ctxStr);
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

// Turn a named-query result into something drawable.
//
// The queries return flat rows - a qualified name, a file, a line, and for the
// hierarchy walks a distance. Edges are not returned as pairs, because the
// queries were written to answer "what is reachable", so the tree is rebuilt
// here by linking each row to the nearest row one hop closer. That is exactly
// what the indentation in `cairn calls` already implies; this makes it explicit
// rather than inventing structure the backend did not report.
void CairnPanel::BuildGraphView(const std::string& queryName) {
    std::vector<GraphNode> nodes;
    std::vector<GraphEdge> edges;
    if (!graph_result_.is_array() || graph_result_.empty()) {
        graph_view_.Clear();
        return;
    }

    // The seed: the symbol the query was asked about, which no row reports
    // because every row is something OTHER than the seed.
    GraphNode seed;
    seed.qualified_name = graph_symbol_.empty() ? queryName : graph_symbol_;
    seed.seed = true;
    seed.distance = 0;
    nodes.push_back(seed);

    for (const Json& row : graph_result_) {
        GraphNode n;
        n.qualified_name = JStr(row, "qualified_name");
        if (n.qualified_name.empty()) n.qualified_name = JStr(row, "caller");
        if (n.qualified_name.empty()) n.qualified_name = JStr(row, "callee");
        if (n.qualified_name.empty()) n.qualified_name = JStr(row, "rel_path");
        if (n.qualified_name.empty()) continue;
        n.rel_path = JStr(row, "rel_path");
        n.start_line = static_cast<int>(JInt(row, "start_line"));
        n.distance = static_cast<int>(JInt(row, "distance"));
        if (n.distance <= 0) n.distance = 1;   // flat queries are all one hop
        nodes.push_back(n);
    }

    for (size_t i = 1; i < nodes.size(); ++i) {
        int parent = 0;                       // the seed, unless something is closer
        for (size_t j = 1; j < i; ++j) {
            if (nodes[j].distance == nodes[i].distance - 1) parent = static_cast<int>(j);
        }
        GraphEdge e;
        e.src = parent;
        e.dst = static_cast<int>(i);
        // Confidence is not in these rows; the queries already filtered by it,
        // so everything drawn here cleared the floor. Full weight, and the view
        // shows uncertainty when a query that does report it is added.
        e.confidence = 1.0f;
        edges.push_back(e);
    }

    graph_view_.SetGraph(std::move(nodes), std::move(edges),
                         queryName + "  -  " + seed.qualified_name);
    show_.graph = true;
}

void CairnPanel::SetStatus(const std::string& text, bool isError) {
    status_text_     = text;
    status_is_error_ = isError;
    status_time_     = ImGui::GetTime();
}

void CairnPanel::SelectRepository(const std::string& repoId) {
    if (repoId.empty()) return;
    repo_id_ = repoId;
    repo_root_.clear();
    for (const RepoInfo& r : repos_) {
        if (r.id == repoId) { repo_root_ = r.root_path; break; }
    }

    files_.clear();
    tree_.clear();
    outline_.clear();
    code_path_.clear();
    code_text_.clear();
    code_lines_.clear();
    code_in_block_.clear();
    conversations_.clear();
    conversation_id_.clear();
    awaiting_new_chat_ = false;
    pending_question_.clear();
    messages_.clear();
    pins_.clear();
    pending_ = PendingApproval();
    proposal_files_.clear();
    graph_queries_.clear();
    graph_query_index_ = -1;
    graph_result_ = Json();
    index_poll_inflight_ = false;

    files_loading_ = true;
    Client().ListFiles(repo_id_, BufStr(file_filter_buf_), 20000);
    Client().GetIndexStatus(repo_id_);
    Client().ListConversations(repo_id_);
    Client().GetGraphQueries(repo_id_);
}

void CairnPanel::SelectConversation(const std::string& id) {
    if (id.empty()) return;
    conversation_id_ = id;
    awaiting_new_chat_ = false;
    pending_question_.clear();
    // Any stream still arriving belongs to the conversation being left. Its
    // events are filtered out by conversation id, but the index into messages_
    // would otherwise point into the new transcript.
    streaming_index_ = -1;
    ask_stage_.clear();
    messages_.clear();
    pins_.clear();
    pending_ = PendingApproval();
    proposal_files_.clear();
    proposal_id_.clear();

    Client().GetMessages(id);
    Client().ListPins(id);
    // THE important call. A change proposal the user never answered is still
    // suspended inside the backend's run; if we did not ask for it here it would
    // simply never resurface after a restart and the run would be stuck for
    // good.
    Client().GetPending(id);
}

void CairnPanel::OpenFile(const std::string& relPath, int jumpLine) {
    if (repo_id_.empty() || relPath.empty()) return;
    if (relPath == code_path_ && !code_lines_.empty()) {
        // Already loaded - just move the viewport.
        if (jumpLine > 0) { scroll_to_line_ = jumpLine; highlight_line_ = jumpLine; }
        return;
    }
    pending_jump_line_ = jumpLine;
    Client().ReadFile(repo_id_, relPath, 0, 0);
}

// A conversation is worth listing only if its name says what it is about. The
// backend has no rename endpoint, so the name has to be right at creation time -
// which means the conversation cannot be created until there is a question to
// name it after. Hence the deferred creation in SubmitQuestion() below.
std::string CairnPanel::TitleFromQuestion(const std::string& question) {
    // First line only, whitespace collapsed: a pasted multi-line question would
    // otherwise put a newline into a combo box entry.
    std::string flat;
    flat.reserve(question.size());
    bool lastWasSpace = false;
    for (char ch : question) {
        if (ch == '\n' || ch == '\r') break;
        const bool isSpace = (ch == ' ' || ch == '\t');
        if (isSpace) {
            if (!flat.empty() && !lastWasSpace) flat.push_back(' ');
            lastWasSpace = true;
        } else {
            flat.push_back(ch);
            lastWasSpace = false;
        }
    }
    while (!flat.empty() && flat.back() == ' ') flat.pop_back();
    if (flat.empty()) return "Untitled chat";

    const size_t kMax = 52;
    if (flat.size() <= kMax) return flat;

    // Cut on a word boundary if there is one in the last third, so titles do not
    // end mid-word more often than they have to.
    size_t cut = flat.rfind(' ', kMax);
    if (cut == std::string::npos || cut < kMax / 2) cut = kMax;
    while (cut > 0 && flat[cut - 1] == ' ') --cut;
    return flat.substr(0, cut) + "...";
}

void CairnPanel::StartNewChat() {
    if (repo_id_.empty()) return;
    // Nothing is sent yet. The conversation is created by the first question,
    // named after it - see TitleFromQuestion above.
    conversation_id_.clear();
    pending_question_.clear();
    awaiting_new_chat_ = true;
    messages_.clear();
    pins_.clear();
    pending_ = PendingApproval();
    proposal_files_.clear();
    proposal_id_.clear();
    trace_id_.clear();
    trace_steps_.clear();
    trace_selected_ = -1;
    streaming_index_ = -1;
    ask_stage_.clear();
    focus_chat_ = true;
    SetStatus("New chat ready. It will be named after your first question.", false);
}

void CairnPanel::StartIndexing(bool full) {
    if (repo_id_.empty() || index_running_) return;
    Client().StartIndex(repo_id_, full);
    index_running_ = true;
}

void CairnPanel::SubmitQuestion() {
    const std::string q = Trim(BufStr(chat_input_));
    if (q.empty()) return;
    if (asking_) return;

    if (conversation_id_.empty()) {
        if (repo_id_.empty()) {
            SetStatus("Open a repository before asking a question.", true);
            return;
        }
        if (!pending_question_.empty()) return;   // creation already in flight

        // Show the question immediately even though nothing has been sent yet -
        // waiting for a round trip before the text appears reads as a dropped
        // keystroke.
        ChatMessage cm;
        cm.role    = "user";
        cm.content = q;
        messages_.push_back(cm);
        scroll_chat_to_bottom_ = true;

        pending_question_ = q;
        asking_ = true;
        ask_stage_ = "Opening the chat";
        ask_started_ = ImGui::GetTime();
        Client().NewConversation(repo_id_, TitleFromQuestion(q));
        if (!chat_input_.empty()) chat_input_[0] = '\0';
        return;
    }

    ChatMessage cm;
    cm.role    = "user";
    cm.content = q;
    messages_.push_back(cm);
    scroll_chat_to_bottom_ = true;

    asking_ = true;
    ask_stage_ = "Sending";
    ask_started_ = ImGui::GetTime();
    Client().Ask(conversation_id_, q);
    if (!chat_input_.empty()) chat_input_[0] = '\0';
}

void CairnPanel::SendDecision(const char* decision, const std::string& note) {
    if (conversation_id_.empty() || !pending_.active) return;
    asking_ = true;            // the run resumes and may generate again
    pending_.active = false;   // hide the buttons so it cannot be double-sent
    revise_open_ = false;
    // Decided, so the diff stops being a question and the panel closes itself.
    // A revision reopens it when the next proposal arrives; Window > Diff viewer
    // reopens it by hand if you want to reread what you just applied.
    show_.proposal = false;
    Client().Resume(conversation_id_, decision, note);
    SetStatus(std::string("Sent decision: ") + decision + ". Waiting for the run to resume.", false);
}

void CairnPanel::RebuildFileTree() {
    tree_.clear();
    tree_.push_back(TreeNode());   // index 0 = root
    tree_[0].name = repo_root_.empty() ? std::string("/") : repo_root_;

    for (size_t fi = 0; fi < files_.size(); ++fi) {
        const std::string& path = files_[fi].rel_path;
        int node = 0;
        size_t start = 0;
        while (start <= path.size()) {
            size_t slash = path.find_first_of("/\\", start);
            const bool last = (slash == std::string::npos);
            const std::string part = last ? path.substr(start) : path.substr(start, slash - start);
            if (part.empty()) {
                if (last) break;
                start = slash + 1;
                continue;
            }
            auto it = tree_[node].children.find(part);
            int child;
            if (it == tree_[node].children.end()) {
                child = static_cast<int>(tree_.size());
                tree_.push_back(TreeNode());
                tree_[child].name = part;
                // Re-fetch `node` after push_back: the vector may have reallocated.
                tree_[node].children.emplace(part, child);
            } else {
                child = it->second;
            }
            if (last) {
                tree_[child].is_file = true;
                tree_[child].file_index = static_cast<int>(fi);
                break;
            }
            node = child;
            start = slash + 1;
        }
    }
}

// ---------------------------------------------------------------------------
// Status strip
// ---------------------------------------------------------------------------

void CairnPanel::DrawStatusStrip() {
    if (!show_.status) return;
    BeginRegionPanel("Backend status", &show_.status, Region::Content);
    const Palette& p = CcaPalette();

    if (ui::Button("Check backend", ui::Tier::Ghost)) {
        health_pending_ = true;
        Client().GetHealth();
        last_health_poll_ = ImGui::GetTime();
    }
    ImGui::SameLine();
    // Cycles rather than toggles, now that there are five. The menu is still the
    // way to pick one directly; this is the "not this one" button.
    if (ui::Button("Next theme", ui::Tier::Ghost)) {
        theme_ = static_cast<Theme>((static_cast<int>(theme_) + 1) % kThemeCount);
        style_dirty_ = true;
        ImGui::MarkIniSettingsDirty();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s  -  View > Theme to choose",
                                                  ThemeName(theme_));
    // The URL used to sit on this same line and was the first thing clipped
    // when the panel was docked narrow. Its own line costs one text height and
    // never truncates.
    CaptionStr(Client().BaseUrl());

    ImGui::Spacing();

    if (health_pending_ && health_error_.empty() && health_.is_null()) {
        StatusDot(p.warn, "Contacting the backend...");
    } else if (!health_error_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.remove);
        StatusDot(p.remove, "Backend unreachable");
        ImGui::PopStyleColor();
        ImGui::PushTextWrapPos(0.0f);
        PushSmall();
        ImGui::TextUnformatted(health_error_.c_str());
        PopFontIfPushed();
        ImGui::PopTextWrapPos();
    } else {
        const bool sqliteOk = JBool(health_, "sqlite", false);
        const bool modelOk  = JBool(health_, "model", false);
        const bool graphOk  = JBool(health_, "graph", false);
        const std::string modelPath    = JStr(health_, "model_path", "(no model reported)");
        const std::string graphBackend = JStr(health_, "graph_backend", "unknown");
        const std::string modelErr     = JStr(health_, "model_error");
        const std::string graphErr     = JStr(health_, "graph_error");
        const int nCtx = JInt(health_, "n_ctx", 0);
        const int gpuLayers = JInt(health_, "n_gpu_layers", 0);

        StatusDot(sqliteOk ? p.add : p.remove, sqliteOk ? "SQLite ready" : "SQLite unavailable");
        ImGui::SameLine(0.0f, Metrics::kSpaceLg);
        StatusDot(modelOk ? p.add : p.remove, modelOk ? "Model loaded" : "Model not loaded");
        ImGui::SameLine(0.0f, Metrics::kSpaceLg);
        StatusDot(graphOk ? p.add : p.warn, graphOk ? "Graph ready" : "Graph degraded");

        ImGui::Spacing();
        PushSmall();
        ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
        ImGui::Text("Model: %s  n_ctx=%d  GPU layers=%d",
                    modelPath.c_str(), nCtx, gpuLayers);
        ImGui::SameLine(0.0f, Metrics::kSpaceLg);
        ImGui::Text("Graph backend: %s", graphBackend.c_str());
        ImGui::PopStyleColor();
        PopFontIfPushed();

        // A failed subsystem must say what broke and what to do, not just go red.
        if (!modelOk) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, p.remove);
            ImGui::PushTextWrapPos(0.0f);
            if (!modelErr.empty()) {
                ImGui::Text("Model: %s", modelErr.c_str());
            } else {
                ImGui::TextUnformatted(
                    "The configured GGUF could not be loaded. Check its path and approval hash.");
            }
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
        if (!graphOk) {
            ImGui::PushStyleColor(ImGuiCol_Text, p.warn);
            ImGui::PushTextWrapPos(0.0f);
            if (!graphErr.empty()) {
                ImGui::Text("Graph: %s", graphErr.c_str());
            } else {
                ImGui::TextUnformatted(
                    "The relationship graph is unavailable, so answers will fall back to "
                    "lexical retrieval only. Re-run a full reindex to rebuild it.");
            }
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
    }

    // Transient status line. Errors persist; successes fade after ten seconds so
    // the strip does not accumulate stale chatter.
    if (!status_text_.empty()) {
        const double age = ImGui::GetTime() - status_time_;
        if (!status_is_error_ && age > 10.0) {
            status_text_.clear();
        } else {
            ImGui::Separator();
            ImGui::PushStyleColor(ImGuiCol_Text, status_is_error_ ? p.remove : p.textMuted);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(status_text_.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
    }

    if (Client().InFlight() > 0) {
        ImGui::SameLine();
        CaptionStr("(" + FormatInt(Client().InFlight()) + " request(s) in flight)");
    }

    ImGui::End();
}

// ---------------------------------------------------------------------------
// Repository
// ---------------------------------------------------------------------------

void CairnPanel::DrawRepositoryPanel() {
    if (!show_.repository) return;
    if (focus_repository_) { focus_repository_ = false; ImGui::SetNextWindowFocus(); }
    BeginRegionPanel("Repository", &show_.repository, Region::Sidebar);
    const Palette& p = CcaPalette();

    ImGui::SeparatorText("Open a repository");
    Caption("Absolute path to the checkout root");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##repopath", "C:\\src\\my-project",
                             repo_path_buf_.data(), repo_path_buf_.size());
    Caption("Display name (optional)");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##reponame", "my-project",
                             repo_name_buf_.data(), repo_name_buf_.size());

    const std::string wantPath = Trim(BufStr(repo_path_buf_));
    ImGui::BeginDisabled(wantPath.empty());
    if (ui::Button("Open repository", ui::Tier::Primary)) {
        Client().OpenRepository(wantPath, Trim(BufStr(repo_name_buf_)));
    }
    ImGui::EndDisabled();
    if (wantPath.empty()) {
        ImGui::SameLine();
        Caption("Enter a path first");
    }

    ImGui::Spacing();
    ImGui::SeparatorText("Known repositories");

    if (repos_.empty()) {
        Caption("None yet. Open one above.");
    } else {
        std::string preview = "(select)";
        for (const RepoInfo& r : repos_) {
            if (r.id == repo_id_) { preview = r.name; break; }
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##repos", preview.c_str())) {
            for (size_t i = 0; i < repos_.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                const bool selected = (repos_[i].id == repo_id_);
                if (ImGui::Selectable(repos_[i].name.c_str(), selected)) {
                    SelectRepository(repos_[i].id);
                }
                if (ImGui::IsItemHovered() && !repos_[i].root_path.empty()) {
                    ImGui::SetTooltip("%s", repos_[i].root_path.c_str());
                }
                if (selected) ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (!repo_root_.empty()) CaptionStr(repo_root_);
    }

    ImGui::Spacing();
    ImGui::SeparatorText("Index");

    ImGui::BeginDisabled(repo_id_.empty() || index_running_);
    if (ui::Button("Index changed files", ui::Tier::Neutral)) {
        Client().StartIndex(repo_id_, false);
        index_running_ = true;
    }
    ImGui::SameLine();
    if (ui::Button("Full reindex", ui::Tier::Neutral)) {
        Client().StartIndex(repo_id_, true);
        index_running_ = true;
    }
    ImGui::EndDisabled();
    // No SameLine: three buttons do not fit a 19%-wide column, and the third was
    // being clipped by the panel edge at every window size.
    if (ui::Button("Refresh status", ui::Tier::Ghost) && !repo_id_.empty()) {
        Client().GetIndexStatus(repo_id_);
    }

    // Real counters, not a spinner: an engineer waiting on a 40k-file index
    // wants to know whether it is moving and how many files failed to parse.
    const Json& run = index_status_.is_object() && index_status_.contains("run")
                          ? index_status_["run"] : EmptyJson();
    const Json& prog = index_status_.is_object() && index_status_.contains("progress")
                           ? index_status_["progress"] : EmptyJson();

    const long long total  = JInt(run, "files_total", 0);
    const long long parsed = JInt(run, "files_parsed", 0);
    const long long failed = JInt(run, "files_failed", 0);
    const std::string stage = JStr(prog, "stage", index_running_ ? "working" : "idle");

    ImGui::Spacing();
    const float frac = (total > 0) ? static_cast<float>(parsed) / static_cast<float>(total) : 0.0f;
    char overlay[96];
    if (total > 0) {
        std::snprintf(overlay, sizeof(overlay), "%lld / %lld files", parsed, total);
    } else {
        std::snprintf(overlay, sizeof(overlay), "%s", index_running_ ? "starting" : "no run yet");
    }
    // The backend is polled every second or so, so the raw fraction arrives in
    // visible steps and a fast index looks like it is stalling and lurching.
    // Easing between samples shows the same information as continuous motion,
    // which is also the honest reading: the work really was continuous.
    ImGui::ProgressBar(motion::Approach(ImGui::GetID("##index_progress"), frac, 0.14f),
                       ImVec2(-FLT_MIN, 0.0f), overlay);

    // Three tiles rather than a run-on line of "Stage: idle Symbols: 0 Edges: 0".
    // These are the numbers that say whether the index is worth trusting, and a
    // number set as a label reads as a caption; set as a figure it reads as a
    // fact. Same information, and now legible from across the desk.
    {
        const struct { const char* label; long long value; } tiles[3] = {
            {"Files",   JInt(run, "files_parsed")},
            {"Symbols", JInt(run, "symbols_written")},
            {"Edges",   JInt(run, "edges_written")},
        };
        const float gap = Metrics::kSpaceSm;
        const float tile_w = (ImGui::GetContentRegionAvail().x - gap * 2.0f) / 3.0f;
        const float tile_h = ImGui::GetTextLineHeight() * 2.9f;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        for (int i = 0; i < 3; ++i) {
            const float x = origin.x + i * (tile_w + gap);
            dl->AddRectFilled(ImVec2(x, origin.y), ImVec2(x + tile_w, origin.y + tile_h),
                              TintU32(p.surfaceRaised, 0.85f), 8.0f);
            dl->AddRect(ImVec2(x, origin.y), ImVec2(x + tile_w, origin.y + tile_h),
                        TintU32(p.border, 0.55f), 8.0f);
            PushSmall();
            dl->AddText(ImVec2(x + 9.0f, origin.y + 6.0f),
                        ImGui::GetColorU32(p.textMuted), tiles[i].label);
            PopFontIfPushed();
            char figure[32];
            std::snprintf(figure, sizeof(figure), "%lld", tiles[i].value);
            dl->AddText(ImVec2(x + 9.0f, origin.y + tile_h - ImGui::GetTextLineHeight() - 6.0f),
                        ImGui::GetColorU32(tiles[i].value > 0 ? p.text : p.textMuted), figure);
        }
        ImGui::Dummy(ImVec2(0.0f, tile_h));
    }

    PushSmall();
    ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
    ImGui::Text("Stage: %s", stage.c_str());
    ImGui::PopStyleColor();
    PopFontIfPushed();

    if (failed > 0) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.warn);
        ImGui::Text("%lld file(s) failed to parse - they are searchable but have no symbols.",
                    failed);
        ImGui::PopStyleColor();
    }
    const std::string runErr = JStr(run, "error");
    if (!runErr.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.remove);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(runErr.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }

    // --- Graph queries ----------------------------------------------------
    ImGui::Spacing();
    ImGui::SeparatorText("Graph queries");
    if (graph_queries_.empty()) {
        CaptionStr(graph_error_.empty() ? "No named queries reported by the backend."
                                        : graph_error_);
    } else {
        const char* preview = (graph_query_index_ >= 0 &&
                               graph_query_index_ < static_cast<int>(graph_queries_.size()))
                                  ? graph_queries_[graph_query_index_].c_str()
                                  : "(select)";
        ImGui::SetNextItemWidth(-120.0f);
        if (ImGui::BeginCombo("##graphq", preview)) {
            for (size_t i = 0; i < graph_queries_.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(graph_queries_[i].c_str(),
                                      static_cast<int>(i) == graph_query_index_)) {
                    graph_query_index_ = static_cast<int>(i);
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        // Most of the named queries take a qualified_name; the panel only ever
        // sent rel_path, so a call-hierarchy query ran against nothing and came
        // back empty with no explanation.
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##graphsymbol", "qualified name, e.g. ns::Class::method",
                                 graph_symbol_buf_.data(), graph_symbol_buf_.size());
        ImGui::BeginDisabled(repo_id_.empty() || graph_query_index_ < 0);
        if (ui::Button("Run query", ui::Tier::Primary)) {
            Json params = Json::object();
            const std::string symbol = Trim(BufStr(graph_symbol_buf_));
            if (!symbol.empty()) params["qualified_name"] = symbol;
            if (!code_path_.empty()) params["rel_path"] = code_path_;
            graph_symbol_ = symbol;
            Client().RunGraphQuery(repo_id_, graph_queries_[graph_query_index_], params);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ui::Button("Open graph view", ui::Tier::Ghost)) {
            show_.graph = true;
            ImGui::SetWindowFocus("Graph");
        }

        if (!graph_error_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, p.remove);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(graph_error_.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        } else if (!graph_result_.is_null()) {
            const std::string dump = graph_result_.dump(2);
            PushMono();
            ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
            if (BeginPlainChild("##graphres", ImVec2(0.0f, 140.0f),
                                ImGuiWindowFlags_HorizontalScrollbar)) {
                ImGui::TextUnformatted(dump.c_str());
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
            PopFontIfPushed();
        }
    }

    ImGui::End();
}

// ---------------------------------------------------------------------------
// File tree
// ---------------------------------------------------------------------------

void CairnPanel::DrawFileTreePanel() {
    if (!show_.files) return;
    BeginRegionPanel("Source tree", &show_.files, Region::Sidebar);

    // Compact mode. A docked panel cannot shrink itself - the dock node owns its
    // width - so "less clutter" here means dropping the chrome rather than the
    // panel: filter box, repository line and separator go, leaving the tree. Drag
    // the dock splitter and you have a narrow rail that stays where you put it.
    // The hide control sits on the panel it hides, so it is where you are
    // already looking rather than up on the menu bar. ImGui has no API for
    // adding a button to a docked window's tab bar next to its close box, so
    // this is the nearest honest place: first row, right-aligned.
    ImGui::Checkbox("Compact", &tree_compact_);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Hide the filter and repository line.\n"
                          "Drag the panel edge to narrow the tree itself.");
    }
    ImGui::SameLine();
    if (ui::SmallButton(tree_all_open_ ? "Collapse all" : "Expand all")) {
        tree_all_open_ = !tree_all_open_;
        tree_set_open_ = true;
    }

    bool filterChanged = false;
    bool reload = false;
    if (!tree_compact_) {
        ImGui::SetNextItemWidth(-90.0f);
        filterChanged = ImGui::InputTextWithHint(
            "##filter", "path prefix, e.g. src/net",
            file_filter_buf_.data(), file_filter_buf_.size(),
            ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        reload = ui::Button("Reload", ui::Tier::Ghost);
    }
    if ((filterChanged || reload) && !repo_id_.empty()) {
        files_loading_ = true;
        Client().ListFiles(repo_id_, BufStr(file_filter_buf_), 20000);
    }

    // Which repository this tree belongs to. The client reopens the last one at
    // startup, so without this line a populated tree looks like it came from
    // nowhere - the panel has to say whose files these are.
    std::string repoLabel;
    for (const RepoInfo& r : repos_) {
        if (r.id == repo_id_) { repoLabel = r.name.empty() ? r.root_path : r.name; break; }
    }

    if (!tree_compact_) {
        PushSmall();
        ImGui::PushStyleColor(ImGuiCol_Text, CcaPalette().textMuted);
        if (repo_id_.empty()) {
            ImGui::TextUnformatted("no repository open");
        } else if (files_loading_) {
            ImGui::Text("%s   -   loading file list...", repoLabel.c_str());
        } else {
            ImGui::Text("%s   -   %d file(s)", repoLabel.c_str(), static_cast<int>(files_.size()));
        }
        ImGui::PopStyleColor();
        PopFontIfPushed();
        if (!repo_root_.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", repo_root_.c_str());
        ImGui::Separator();
    }

    if (BeginPlainChild("##filetree", ImVec2(0.0f, 0.0f),
                        ImGuiWindowFlags_HorizontalScrollbar)) {
        if (tree_.empty()) {
            Caption(repo_id_.empty() ? "Open a repository to see its files."
                                 : "No files matched.");
        } else {
            // Draw the root's children directly; showing a single root node that
            // is always open just wastes an indent level.
            for (const auto& kv : tree_[0].children) DrawTreeNode(kv.second);
        }
    }
    ImGui::EndChild();

    // One-shot: applied while the nodes are drawn, then cleared so the user can
    // still open and close individual folders afterwards.
    tree_set_open_ = false;

    ImGui::End();
}

void CairnPanel::DrawTreeNode(int nodeIndex) {
    if (nodeIndex < 0 || nodeIndex >= static_cast<int>(tree_.size())) return;
    const TreeNode& node = tree_[nodeIndex];

    // PushID per row: two files called "queue.cpp" in different directories
    // would otherwise share an ImGui ID and fight over selection state.
    ImGui::PushID(nodeIndex);

    if (node.is_file) {
        const FileEntry* fe = (node.file_index >= 0 &&
                               node.file_index < static_cast<int>(files_.size()))
                                  ? &files_[node.file_index] : nullptr;
        const bool selected = fe && fe->rel_path == code_path_;

        ImGui::TreeNodeEx("##file",
                          ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                              ImGuiTreeNodeFlags_SpanAvailWidth |
                              (selected ? ImGuiTreeNodeFlags_Selected : 0),
                          "%s", node.name.c_str());

        if (ImGui::IsItemClicked() && fe) OpenFile(fe->rel_path, 0);

        if (fe) {
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s\n%s  -  %s  -  parse: %s",
                                  fe->rel_path.c_str(),
                                  fe->language.empty() ? "unknown language" : fe->language.c_str(),
                                  FormatBytes(fe->size_bytes).c_str(),
                                  fe->parse_status.empty() ? "unknown" : fe->parse_status.c_str());
            }
            if (ImGui::BeginPopupContextItem("##filectx")) {
                if (ImGui::MenuItem("Open in code viewer")) OpenFile(fe->rel_path, 0);
                const bool canPin = !conversation_id_.empty();
                if (ImGui::MenuItem("Pin to chat context", nullptr, false, canPin)) {
                    Client().AddPin(conversation_id_, fe->rel_path);
                }
                if (!canPin) Caption("Start a chat to pin files");
                ImGui::EndPopup();
            }
            // Files that failed to parse are flagged inline; the user needs to
            // know an answer about this file may be lexical-only.
            if (fe->parse_status == "failed" || fe->parse_status == "error") {
                ImGui::SameLine();
                PushSmall();
                ImGui::PushStyleColor(ImGuiCol_Text, CcaPalette().warn);
                ImGui::TextUnformatted("unparsed");
                ImGui::PopStyleColor();
                PopFontIfPushed();
            }
        }
    } else {
        // Expand all / Collapse all drives every folder for exactly one frame.
        // SetNextItemOpen without the one-shot guard would pin folders open and
        // make them impossible to close by hand.
        if (tree_set_open_) ImGui::SetNextItemOpen(tree_all_open_);
        const bool open = ImGui::TreeNodeEx("##dir",
                                            ImGuiTreeNodeFlags_SpanAvailWidth,
                                            "%s", node.name.c_str());
        if (open) {
            for (const auto& kv : node.children) DrawTreeNode(kv.second);
            ImGui::TreePop();
        }
    }

    ImGui::PopID();
}

// ---------------------------------------------------------------------------
// Code viewer
// ---------------------------------------------------------------------------


// ---------------------------------------------------------------------------
// C++ syntax colouring
//
// A small hand-written lexer, not tree-sitter. The parser lives in the Python
// backend; shipping one into the client to colour text would mean a second
// grammar to keep in step for no correctness gain - highlighting that is wrong
// occasionally is a cosmetic defect, whereas an index that is wrong is not.
// This is deliberately approximate: it does not know types from identifiers and
// makes no attempt to. It knows keywords, strings, chars, numbers, comments and
// preprocessor lines, which is most of what the eye uses to find its place.
// ---------------------------------------------------------------------------
namespace {

const ImVec4 kSynKeyword{0.52f, 0.68f, 1.00f, 1.00f};
const ImVec4 kSynString {0.83f, 0.64f, 0.44f, 1.00f};
const ImVec4 kSynComment{0.44f, 0.51f, 0.58f, 1.00f};
const ImVec4 kSynNumber {0.74f, 0.63f, 0.88f, 1.00f};
const ImVec4 kSynPre    {0.80f, 0.56f, 0.74f, 1.00f};

bool IsWordChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

bool IsCppKeyword(const std::string& w) {
    static const std::unordered_set<std::string> kKeywords = {
        "alignas","alignof","asm","auto","bool","break","case","catch","char",
        "char8_t","char16_t","char32_t","class","concept","const","consteval",
        "constexpr","constinit","const_cast","continue","co_await","co_return",
        "co_yield","decltype","default","delete","do","double","dynamic_cast",
        "else","enum","explicit","export","extern","false","float","for","friend",
        "goto","if","inline","int","long","mutable","namespace","new","noexcept",
        "nullptr","operator","private","protected","public","register",
        "reinterpret_cast","requires","return","short","signed","sizeof","static",
        "static_assert","static_cast","struct","switch","template","this",
        "thread_local","throw","true","try","typedef","typeid","typename","union",
        "unsigned","using","virtual","void","volatile","wchar_t","while",
        "override","final","size_t","uint8_t","uint16_t","uint32_t","uint64_t",
        "int8_t","int16_t","int32_t","int64_t",
    };
    return kKeywords.find(w) != kKeywords.end();
}

// Draws one line as coloured runs. `inBlock` carries /* */ state in and out.
void DrawCodeLineColoured(const std::string& line, bool& inBlock, const ImVec4& plain) {
    if (line.empty()) { ImGui::TextUnformatted(" "); return; }

    std::string run;
    ImVec4 runCol = plain;
    bool first = true;

    const auto flush = [&]() {
        if (run.empty()) return;
        if (!first) ImGui::SameLine(0.0f, 0.0f);
        first = false;
        ImGui::PushStyleColor(ImGuiCol_Text, runCol);
        ImGui::TextUnformatted(run.c_str());
        ImGui::PopStyleColor();
        run.clear();
    };
    const auto emit = [&](char c, const ImVec4& col) {
        if (!run.empty() && (col.x != runCol.x || col.y != runCol.y || col.z != runCol.z))
            flush();
        runCol = col;
        run.push_back(c);
    };

    size_t i = 0;
    const size_t n = line.size();

    // A preprocessor line is coloured whole; its string literal still reads as
    // one, which is what you want on an #include.
    size_t firstNonSpace = line.find_first_not_of(" \t");
    const bool preprocessor =
        !inBlock && firstNonSpace != std::string::npos && line[firstNonSpace] == '#';

    while (i < n) {
        if (inBlock) {
            const size_t close = line.find("*/", i);
            const size_t stop = (close == std::string::npos) ? n : close + 2;
            for (; i < stop; ++i) emit(line[i], kSynComment);
            if (close != std::string::npos) inBlock = false;
            continue;
        }
        if (line[i] == '/' && i + 1 < n && line[i + 1] == '/') {
            for (; i < n; ++i) emit(line[i], kSynComment);
            break;
        }
        if (line[i] == '/' && i + 1 < n && line[i + 1] == '*') {
            inBlock = true;
            emit(line[i++], kSynComment);
            continue;
        }
        if (line[i] == '"' || line[i] == '\'') {
            const char quote = line[i];
            emit(line[i++], kSynString);
            while (i < n) {
                const char c = line[i];
                emit(c, kSynString);
                ++i;
                if (c == '\\' && i < n) { emit(line[i], kSynString); ++i; continue; }
                if (c == quote) break;
            }
            continue;
        }
        if (IsWordChar(line[i])) {
            const size_t start = i;
            while (i < n && IsWordChar(line[i])) ++i;
            const std::string word = line.substr(start, i - start);
            ImVec4 col = plain;
            if (preprocessor)                    col = kSynPre;
            else if (word[0] >= '0' && word[0] <= '9') col = kSynNumber;
            else if (IsCppKeyword(word))         col = kSynKeyword;
            for (char c : word) emit(c, col);
            continue;
        }
        emit(line[i], preprocessor ? kSynPre : plain);
        ++i;
    }
    flush();
    if (first) ImGui::TextUnformatted(" ");
}

}  // namespace

void CairnPanel::DrawCodeViewer() {
    if (!show_.code) return;
    BeginRegionPanel("Code", &show_.code, Region::Content);

    const Palette& p = CcaPalette();

    // Above the empty-file early return: with no file open the panel is at its
    // least useful and most worth collapsing, and that was exactly the state in
    // which the button did not exist.
    // On the panel's inner edge, mirroring the tree's. Both collapse controls
    // then sit facing the centre, on the side the panel folds away towards, and
    // the glyph points the way it will move.
    // Shares the header row with the file path rather than taking one of its
    // own: a row spent on a control is a row of source you cannot see.
    if (code_path_.empty()) {
        Caption("Select a file in the Files panel, or click a citation in Chat.");
        ImGui::End();
        return;
    }

    ImGui::TextUnformatted(code_path_.c_str());   // same row as the collapse button
    PushSmall();
    ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
    ImGui::Text("%lld line(s)%s", code_total_lines_,
                code_truncated_ ? "  -  showing a partial range" : "");
    ImGui::PopStyleColor();
    PopFontIfPushed();

    ImGui::SetNextItemWidth(90.0f);
    if (ImGui::InputTextWithHint("##goto", "line",
                                 goto_line_buf_.data(), goto_line_buf_.size(),
                                 ImGuiInputTextFlags_CharsDecimal |
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
        const int line = std::atoi(goto_line_buf_.data());
        if (line > 0) { scroll_to_line_ = line; highlight_line_ = line; }
    }

    // Pinning was reachable only from a Source tree right-click and a button
    // inside the Pinned panel - so the one action the agent needs before it
    // will modify a file was the hardest thing in the UI to find. It belongs on
    // the file you are already looking at.
    const bool isPinned =
        std::find(pins_.begin(), pins_.end(), code_path_) != pins_.end();
    const bool canPinHere = !conversation_id_.empty();
    ImGui::SameLine(0.0f, Metrics::kSpaceSm);
    ImGui::BeginDisabled(!canPinHere);
    if (ui::Button(isPinned ? "Unpin from chat" : "Pin to chat", ui::Tier::Ghost)) {
        if (isPinned) Client().RemovePin(conversation_id_, code_path_);
        else          Client().AddPin(conversation_id_, code_path_);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(canPinHere
            ? "Pinned files are sent ahead of retrieved context.\n"
              "A single pinned file is also the target for a change request."
            : "Start a chat to pin files");
    }
    ImGui::SameLine();
    if (ui::Button("Go to line", ui::Tier::Ghost)) {
        const int line = std::atoi(goto_line_buf_.data());
        if (line > 0) { scroll_to_line_ = line; highlight_line_ = line; }
    }
    ImGui::SameLine();
    ImGui::Checkbox("Selectable text", &code_selectable_);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "On: the file is a read-only text box, so you can select and copy.\n"
            "Off: a clipped list renderer that stays smooth on very large files.");
    }
    if (code_truncated_) {
        ImGui::SameLine();
        if (ui::Button("Load whole file", ui::Tier::Ghost) && !repo_id_.empty()) {
            Client().ReadFile(repo_id_, code_path_, 1, static_cast<int>(code_total_lines_));
        }
    }

    // Outline, if the backend produced one. Collapsed by default so it never
    // steals room from the code itself.
    if (!outline_.empty() && ImGui::CollapsingHeader("Outline")) {
        for (size_t i = 0; i < outline_.size(); ++i) {
            const Json& s = outline_[i];
            ImGui::PushID(static_cast<int>(i));
            const std::string name = JStr(s, "qualified_name", JStr(s, "name").c_str());
            const std::string kind = JStr(s, "kind");
            const int startLine = static_cast<int>(JInt(s, "start_line"));
            if (ImGui::Selectable(name.empty() ? "(unnamed)" : name.c_str())) {
                scroll_to_line_ = startLine;
                highlight_line_ = startLine;
            }
            ImGui::SameLine();
            PushSmall();
            ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
            ImGui::Text("%s  %d", kind.c_str(), startLine);
            ImGui::PopStyleColor();
            PopFontIfPushed();
            ImGui::PopID();
        }
        ImGui::Separator();
    }

    PushMono();
    const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
    const int   firstLine  = static_cast<int>(code_start_line_ > 0 ? code_start_line_ : 1);

    if (code_selectable_) {
        // ImGui's multiline input begins a child window internally, so setting
        // the *next window's* scroll here is what positions the view - and,
        // unlike SetScrollY, it takes effect on this same frame.
        if (scroll_to_line_ > 0) {
            const float y = static_cast<float>(std::max(0, scroll_to_line_ - firstLine)) *
                            ImGui::GetTextLineHeight();
            ImGui::SetNextWindowScroll(ImVec2(-1.0f, std::max(0.0f, y - lineHeight * 3.0f)));
            scroll_to_line_ = -1;
        }
        // ReadOnly means ImGui never writes to the buffer, so handing it the
        // std::string's storage is safe. The +1 is the terminator.
        if (code_buf_.empty()) code_buf_.push_back('\0');
        ImGui::InputTextMultiline("##code",
                                  code_buf_.data(),
                                  code_buf_.size(),
                                  ImVec2(-FLT_MIN, -FLT_MIN),
                                  ImGuiInputTextFlags_ReadOnly);
    } else {
        if (BeginPlainChild("##codelist", ImVec2(0.0f, 0.0f),
                            ImGuiWindowFlags_HorizontalScrollbar)) {
            if (scroll_to_line_ > 0) {
                const float y = static_cast<float>(std::max(0, scroll_to_line_ - firstLine)) *
                                lineHeight;
                ImGui::SetScrollY(std::max(0.0f, y - lineHeight * 3.0f));
                scroll_to_line_ = -1;
            }

            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float fullWidth = ImGui::GetContentRegionAvail().x;

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(code_lines_.size()), lineHeight);
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const int lineNo = firstLine + i;
                    if (lineNo == highlight_line_) {
                        const ImVec2 pos = ImGui::GetCursorScreenPos();
                        dl->AddRectFilled(pos,
                                          ImVec2(pos.x + std::max(fullWidth, 1.0f),
                                                 pos.y + lineHeight),
                                          TintU32(p.accent, 0.16f));
                    }
                    bool inBlock = (i < static_cast<int>(code_in_block_.size()))
                                       ? code_in_block_[i] != 0 : false;
                    DrawCodeLineColoured(code_lines_[i], inBlock, p.text);
                }
            }
            clipper.End();
        }
        ImGui::EndChild();
    }
    PopFontIfPushed();

    ImGui::End();
}

// ---------------------------------------------------------------------------
// Chat
// ---------------------------------------------------------------------------

void CairnPanel::DrawChatPanel() {
    if (!show_.chat) return;
    if (focus_chat_) { focus_chat_ = false; ImGui::SetNextWindowFocus(); }
    BeginRegionPanel("Chat", &show_.chat, Region::Centre);

    const Palette& p = CcaPalette();

    // --- conversation selector -------------------------------------------
    ImGui::BeginDisabled(repo_id_.empty());
    {
        GhostButton ghost(p);
        if (ui::Button("New chat", ui::Tier::Ghost)) StartNewChat();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();

    std::string convPreview = conversation_id_.empty()
        ? (awaiting_new_chat_ ? "(new chat - ask something to name it)"
                              : "(no chat selected)")
        : conversation_id_;
    for (const ConversationInfo& c : conversations_) {
        if (c.id == conversation_id_) { convPreview = c.title; break; }
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##conversations", convPreview.c_str())) {
        for (size_t i = 0; i < conversations_.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const bool selected = conversations_[i].id == conversation_id_;
            if (ImGui::Selectable(conversations_[i].title.c_str(), selected)) {
                SelectConversation(conversations_[i].id);
            }
            if (selected) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    ImGui::Separator();

    // --- transcript -------------------------------------------------------
    const float inputHeight = ImGui::GetTextLineHeight() * 4.0f +
                              ImGui::GetFrameHeightWithSpacing() +
                              ImGui::GetTextLineHeightWithSpacing() +   // the progress line
                              Metrics::kSpaceLg;
    if (messages_.size() != last_message_count_) {
        last_message_count_ = messages_.size();
        last_message_at_ = ImGui::GetTime();
    }
    if (BeginPlainChild("##transcript", ImVec2(0.0f, -inputHeight))) {
        // An empty transcript is the moment a new user decides whether this
        // thing is usable. A blank panel teaches nothing; these four cards say
        // what kinds of question the system can answer AND set the wording that
        // classifies correctly - which is the failure that is otherwise invisible
        // (a change request phrased as a musing classifies `general`, never
        // reaches propose_change, and looks like a refusal).
        if (messages_.empty() && !asking_) {
            const struct { const char* title; const char* sub; const char* prompt; } kStarters[4] = {
                {"Explain a symbol", "what it does and what it touches",
                 "Explain what Scheduler::submit does and what it touches"},
                {"Find callers", "every call site, from the graph",
                 "Who calls Logger::info?"},
                {"Trace a path", "how one thing reaches another",
                 "How does main reach Queue::push?"},
                {"Propose a change", "drafts a diff you approve",
                 "Change Scheduler to log a message when a task completes"},
            };
            ImGui::Dummy(ImVec2(0.0f, Metrics::kSpaceLg));
            PushUi();
            ImGui::PushStyleColor(ImGuiCol_Text, p.text);
            ImGui::TextUnformatted("Ask about this repository");
            ImGui::PopStyleColor();
            PopFontIfPushed();
            PushSmall();
            ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
            ImGui::TextUnformatted(
                repo_id_.empty()
                    ? "Open and index a repository first - the answers come from the index, not the model."
                    : "Answers cite the files they came from. Pin a file to make it the target of a change.");
            ImGui::PopStyleColor();
            PopFontIfPushed();
            ImGui::Dummy(ImVec2(0.0f, Metrics::kSpaceMd));

            const float gap = Metrics::kSpaceSm;
            const float card_w = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
            const float card_h = ImGui::GetTextLineHeightWithSpacing() * 2.6f;
            for (int i = 0; i < 4; ++i) {
                ImGui::PushID(i);
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const bool clicked = ImGui::InvisibleButton("##starter", ImVec2(card_w, card_h));
                const bool hot = ImGui::IsItemHovered();
                const float lift = motion::Approach(ImGui::GetID("##starter_hot"),
                                                    hot ? 1.0f : 0.0f, 0.34f);
                ImDrawList* dl = ImGui::GetWindowDrawList();
                dl->AddRectFilled(at, ImVec2(at.x + card_w, at.y + card_h),
                                  TintU32(p.surfaceRaised, 0.55f + 0.35f * lift), 9.0f);
                dl->AddRect(at, ImVec2(at.x + card_w, at.y + card_h),
                            TintU32(p.accent, 0.20f + 0.55f * lift), 9.0f);
                dl->AddText(ImVec2(at.x + 11.0f, at.y + 8.0f),
                            ImGui::GetColorU32(p.text), kStarters[i].title);
                PushSmall();
                dl->AddText(ImVec2(at.x + 11.0f, at.y + card_h * 0.55f),
                            ImGui::GetColorU32(p.textMuted), kStarters[i].sub);
                PopFontIfPushed();
                if (clicked && !chat_input_.empty()) {
                    // Fills the box rather than sending. The wording is a
                    // starting point, not a command - and a card that fires a
                    // request on one click is a card people stop trusting.
                    std::snprintf(chat_input_.data(), chat_input_.size(), "%s",
                                  kStarters[i].prompt);
                    focus_chat_ = true;
                }
                ImGui::PopID();
                if (i % 2 == 0) ImGui::SameLine(0.0f, gap);
            }
            ImGui::Dummy(ImVec2(0.0f, Metrics::kSpaceSm));
        }

        for (size_t i = 0; i < messages_.size(); ++i) {
            const ChatMessage& m = messages_[i];
            ImGui::PushID(static_cast<int>(i));

            const bool isUser = (m.role == "user");

            // Each turn is drawn as a card so a long transcript reads as a
            // conversation rather than one continuous wall. The card is painted
            // *behind* the text using a draw-list channel split, because the
            // height is not known until the wrapped text has been laid out.
            //
            // The colour carries the role: your turns take an accent wash, the
            // assistant a neutral one, an error a red one - and each keeps a
            // saturated bar down its left edge so the role survives being
            // skim-read, or read by someone who cannot separate the two washes.
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImDrawListSplitter splitter;
            splitter.Split(dl, 2);
            splitter.SetCurrentChannel(dl, 1);

            const ImVec4 roleCol = m.is_error ? p.remove : (isUser ? p.accent : p.add);

            // Only the newest message animates, and only for ~180ms after it
            // arrives. Fading the whole transcript on every redraw would make
            // scrolling feel like the UI is thinking; fading the newest one
            // answers "did that just appear, or was it always there".
            float appear = 1.0f;
            if (i + 1 == messages_.size() && last_message_at_ > 0.0) {
                const double age = ImGui::GetTime() - last_message_at_;
                appear = motion::EaseOut(static_cast<float>(age / 0.18));
            }

            // Your turns sit right, the assistant's sit left. Side is a stronger
            // signal than colour: it survives a glance, a screenshot and a
            // colour-blind reader, and it is what makes a long transcript
            // scannable as a conversation instead of a log.
            //
            // The bubble is measured, not guessed - CalcTextSize with the wrap
            // width returns the height the text will actually occupy, and a
            // short line then gets a short bubble rather than a full-width band
            // with one word in it.
            const float availW = ImGui::GetContentRegionAvail().x;
            const float maxW   = availW * 0.76f;
            const ImVec2 textSz = ImGui::CalcTextSize(m.content.c_str(), nullptr, false, maxW);
            float bubbleW = textSz.x;
            if (!isUser) bubbleW = maxW;   // answers carry citations and metadata
            bubbleW = std::min(maxW, std::max(bubbleW, ImGui::CalcTextSize("Assistant").x));

            const float xOff = isUser ? std::max(availW - bubbleW - Metrics::kSpaceMd,
                                                 Metrics::kSpaceSm)
                                      : Metrics::kSpaceSm;
            ImGui::Indent(xOff);
            ImGui::BeginGroup();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + bubbleW);

            PushSmall();
            {
                const char* who = isUser ? "You" : (m.is_error ? "Client" : "Assistant");
                if (isUser) {
                    const float lw = ImGui::CalcTextSize(who).x;
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(bubbleW - lw, 0.0f));
                }
                ImGui::PushStyleColor(ImGuiCol_Text, roleCol);
                ImGui::TextUnformatted(who);
                ImGui::PopStyleColor();
            }
            PopFontIfPushed();

            ImGui::PushStyleColor(ImGuiCol_Text, m.is_error ? p.remove : p.text);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(m.content.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();

            // A blinking caret on the message being written. ASCII on purpose:
            // the fonts are loaded with the default glyph range, so a block
            // character would come out as a hollow box.
            if (m.streaming) {
                ImGui::SameLine(0.0f, 2.0f);
                // A hard on/off blink at 1Hz reads as a fault indicator. A
                // sine fade at the same rate reads as "working", which is what
                // it means - and it never fully disappears, so the line does not
                // appear to lose a character.
                const float phase = static_cast<float>(ImGui::GetTime()) * 3.4f;
                const float glow = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(phase));
                ImGui::PushStyleColor(ImGuiCol_Text,
                                      ImVec4(p.accent.x, p.accent.y, p.accent.z, glow));
                ImGui::TextUnformatted("|");
                ImGui::PopStyleColor();
            }

            // Per-answer provenance. A thin answer is only defensible if the
            // user can see how much context reached the model and how much was
            // thrown away, so these three numbers are always shown when known.
            if (!isUser && !m.is_error) {
                std::string meta;
                if (!m.intent.empty()) meta += "intent " + m.intent;
                if (m.context_tokens >= 0) {
                    if (!meta.empty()) meta += "   ";
                    meta += "context " + FormatInt(m.context_tokens) + " tok";
                }
                if (m.dropped_chunks >= 0) {
                    if (!meta.empty()) meta += "   ";
                    meta += "dropped " + FormatInt(m.dropped_chunks) + " chunk(s)";
                }
                if (!meta.empty()) CaptionStr(meta);

                if (m.dropped_chunks > 0) {
                    PushSmall();
                    ImGui::PushStyleColor(ImGuiCol_Text, p.warn);
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextUnformatted(
                        "Some retrieved context did not fit in the model's window. Pin the "
                        "files that matter and ask again for a fuller answer.");
                    ImGui::PopTextWrapPos();
                    ImGui::PopStyleColor();
                    PopFontIfPushed();
                }

                DrawCitationChips(m, static_cast<int>(i));

                if (!m.trace_id.empty()) {
                    if (ui::SmallButton("Show trace")) {
                        trace_id_ = m.trace_id;
                        Client().GetTrace(trace_id_);
                        // Trace and Proposed change share a dock node in the
                        // default layout, so asking for one has to raise its tab.
                        show_.trace  = true;
                        focus_trace_ = true;
                    }
                    if (!m.proposal_id.empty()) {
                        ImGui::SameLine();
                        if (ui::SmallButton("Show proposed change")) {
                            Client().GetProposal(m.proposal_id);
                            show_.proposal  = true;
                            focus_proposal_ = true;
                        }
                    }
                }
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::PopTextWrapPos();
            ImGui::EndGroup();
            ImGui::Unindent(xOff);
            {
                const ImVec2 mn = ImGui::GetItemRectMin();
                const ImVec2 mx = ImGui::GetItemRectMax();
                const float pad = Metrics::kSpaceSm;
                const ImVec2 a0(mn.x - pad, mn.y - pad * 0.6f);
                const ImVec2 a1(mx.x + pad, mx.y + pad * 0.6f);
                splitter.SetCurrentChannel(dl, 0);
                dl->AddRectFilled(a0, a1,
                                  TintU32(roleCol, (m.is_error ? 0.14f : 0.10f) * appear), 10.0f);
                // The spine goes on the outer edge - the side the bubble is
                // anchored to - so the two roles mirror rather than repeat.
                if (isUser) {
                    dl->AddRectFilled(ImVec2(a1.x - 2.5f, a0.y + 4.0f),
                                      ImVec2(a1.x, a1.y - 4.0f),
                                      TintU32(roleCol, 0.90f * appear), 2.0f);
                } else {
                    dl->AddRectFilled(ImVec2(a0.x, a0.y + 4.0f),
                                      ImVec2(a0.x + 2.5f, a1.y - 4.0f),
                                      TintU32(roleCol, 0.90f * appear), 2.0f);
                }
                splitter.Merge(dl);
            }
            ImGui::Spacing();

            ImGui::PopID();
        }

        if (asking_) {
            ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
            ImGui::TextUnformatted("Working - the local model is generating.");
            ImGui::PopStyleColor();
        }

        if (scroll_chat_to_bottom_) {
            ImGui::SetScrollHereY(1.0f);
            scroll_chat_to_bottom_ = false;
        }
    }
    ImGui::EndChild();

    // --- progress ---------------------------------------------------------
    // The single most important line in this panel. Before it existed, the
    // thirty to ninety seconds an 8B model takes on CPU were indistinguishable
    // from a hung application.
    if (asking_) {
        static const char* const kDots[] = {".", "..", "..."};
        const char* dots = kDots[static_cast<int>(ImGui::GetTime() * 2.0) % 3];
        const double elapsed = ask_started_ > 0.0 ? ImGui::GetTime() - ask_started_ : 0.0;
        PushSmall();
        ImGui::PushStyleColor(ImGuiCol_Text, p.accent);
        ImGui::Text("%s%s   %.0fs", ask_stage_.empty() ? "Working" : ask_stage_.c_str(),
                    dots, elapsed);
        ImGui::PopStyleColor();
        PopFontIfPushed();
    } else {
        ImGui::NewLine();   // hold the space so the input box does not jump
    }

    // The decision belongs where the conversation is. Sending the user to
    // another panel to answer a question the assistant just asked is how the
    // first GUI interrupt went unnoticed entirely - the run had suspended and
    // nothing in the chat could act on it. The diff still lives in the Proposed
    // change panel, where there is room for it; the decision does not need room.
    if (pending_.active) {
        // A run that suspended while you were reading the transcript is the one
        // event in this UI that genuinely needs to interrupt you. The card glows
        // once when the proposal id changes and then settles - a pulse tied to
        // arrival rather than a permanent highlight, because a highlight that is
        // always on is furniture within a minute.
        const float attention = motion::Pulse(
            ImGui::GetID("##decision_arrival"),
            ImHashStr(pending_.proposal_id.c_str()), 1.6f);
        if (attention > 0.001f) {
            const ImVec2 mn = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            const float h = ImGui::GetTextLineHeightWithSpacing() * 2.4f;
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(mn.x - 4.0f, mn.y - 4.0f), ImVec2(mn.x + w + 4.0f, mn.y + h),
                TintU32(p.warn, 0.16f * attention), 8.0f);
        }
        ImGui::PushStyleColor(ImGuiCol_Text, p.warn);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::Text("Paused on a proposed change to %s  (+%lld -%lld)%s",
                    pending_.rel_path.empty() ? "this repository" : pending_.rel_path.c_str(),
                    static_cast<long long>(pending_.lines_added),
                    static_cast<long long>(pending_.lines_removed),
                    pending_.revision_count > 0 ? "  - revised" : "");
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();

        const auto offers = [this](const char* what) {
            return std::find(pending_.options.begin(), pending_.options.end(),
                             std::string(what)) != pending_.options.end();
        };
        if (offers("approve")) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(p.add.x, p.add.y, p.add.z, 0.22f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(p.add.x, p.add.y, p.add.z, 0.34f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(p.add.x, p.add.y, p.add.z, 0.46f));
            if (ui::Button("Apply change##chat", ui::Tier::Positive)) SendDecision("approve", std::string());
            ImGui::PopStyleColor(3);
            ImGui::SameLine();
        }
        if (offers("reject")) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(p.remove.x, p.remove.y, p.remove.z, 0.18f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(p.remove.x, p.remove.y, p.remove.z, 0.30f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(p.remove.x, p.remove.y, p.remove.z, 0.42f));
            if (ui::Button("Discard##chat", ui::Tier::Destructive)) SendDecision("reject", std::string());
            ImGui::PopStyleColor(3);
            ImGui::SameLine();
        }
        if (ui::Button("Review diff##chat", ui::Tier::Ghost)) {
            show_.proposal = true;
            ImGui::SetWindowFocus("Diff viewer");
        }
        if (offers("revise")) {
            ImGui::SameLine();
            if (ui::Button(revise_open_ ? "Cancel note##chat" : "Ask for a revision##chat",
                           ui::Tier::Ghost)) {
                revise_open_ = !revise_open_;
            }
        }
        if (revise_open_) {
            ImGui::InputTextMultiline("##revisenotechat",
                                      revise_note_buf_.data(), revise_note_buf_.size(),
                                      ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 2.5f));
            const std::string note = Trim(BufStr(revise_note_buf_));
            ImGui::BeginDisabled(note.empty());
            if (ui::Button("Send revision request##chat", ui::Tier::Primary)) {
                SendDecision("revise", note);
                if (!revise_note_buf_.empty()) revise_note_buf_[0] = '\0';
            }
            ImGui::EndDisabled();
        }
    }

    // --- input ------------------------------------------------------------
    // Enter sends, Shift+Enter inserts a newline.
    //
    // ImGui has no native Shift+Enter mode, so this uses CtrlEnterForNewLine
    // (which makes plain Enter validate) and then, when the widget reports a
    // validation while Shift was held, treats it as "insert a newline" instead
    // of "send" and re-focuses the box. Doing it on the outside of the widget
    // means it does not depend on ImGui's internal callback ordering.
    ImGuiIO& io = ImGui::GetIO();
    // Gate on the repository, NOT on the conversation. Since New chat stopped
    // creating a conversation up front, conversation_id_ is legitimately empty
    // right up until the first question is sent - and gating on it here left the
    // box permanently disabled, with no way to ever type the question that would
    // have created the conversation.
    const bool busy = asking_ || repo_id_.empty();

    ImGui::BeginDisabled(busy);
    const ImGuiInputTextFlags flags = ImGuiInputTextFlags_EnterReturnsTrue |
                                      ImGuiInputTextFlags_CtrlEnterForNewLine;
    const bool validated = ImGui::InputTextMultiline(
        "##ask", chat_input_.data(), chat_input_.size(),
        ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 4.0f), flags);
    ImGui::EndDisabled();

    bool submit = false;
    if (validated) {
        if (io.KeyShift) {
            std::string cur = BufStr(chat_input_);
            cur.push_back('\n');
            if (cur.size() + 1 < chat_input_.size()) SetBuf(chat_input_, cur);
            ImGui::SetKeyboardFocusHere(-1);   // -1 = the item we just submitted
        } else {
            submit = true;
        }
    }

    ImGui::BeginDisabled(busy || Trim(BufStr(chat_input_)).empty());
    {
        PrimaryButton primary(p);
        if (ui::Button("Send question", ui::Tier::Primary)) submit = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    Caption("Enter sends  -  Shift+Enter or Ctrl+Enter for a new line");

    if (submit && !busy) SubmitQuestion();

    ImGui::End();
}

void CairnPanel::DrawCitationChips(const ChatMessage& msg, int msgIndex) {
    if (msg.citations.empty()) return;

    const Palette& p = CcaPalette();

    // Chips: rounder than normal frames, small font, a coloured provenance tag.
    // The rounding override is local and popped immediately so it cannot leak
    // into the rest of the panel.
    // Wrapping OFF for the whole chip row. The transcript sets a wrap position so
    // prose reflows inside the bubble, but a chip row is laid out by hand with
    // SameLine - under an inherited wrap position the provenance tag next to each
    // chip wrapped *per character* and came out as a vertical column of letters.
    // Wrapping is for paragraphs; this is a row of objects.
    ImGui::PushTextWrapPos(-1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(Metrics::kSpaceSm, Metrics::kSpaceXs - 1.0f));
    PushSmall();

    // Screen-space right edge of the content region; GetItemRectMax() below is
    // also screen space, so the two are directly comparable. Computed from the
    // cursor rather than GetWindowContentRegionMax(), which is obsolete in
    // ImGui 1.90+ and disappears entirely under IMGUI_DISABLE_OBSOLETE_FUNCTIONS.
    // Measured from the bubble, not the window: the transcript indents each
    // message, so the window's available width overruns the card it sits in.
    const float wrapAt = ImGui::GetCursorScreenPos().x +
                         std::max(ImGui::GetContentRegionAvail().x - Metrics::kSpaceMd, 80.0f);
    for (size_t i = 0; i < msg.citations.size(); ++i) {
        const Citation& c = msg.citations[i];
        ImGui::PushID(msgIndex * 1000 + static_cast<int>(i));

        char label[512];
        std::snprintf(label, sizeof(label), "%s:%d-%d",
                      c.rel_path.c_str(), c.start_line, c.end_line);

        const ImVec4 tagCol = SourceColour(c.source);
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImVec4(tagCol.x, tagCol.y, tagCol.z, 0.14f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              ImVec4(tagCol.x, tagCol.y, tagCol.z, 0.26f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                              ImVec4(tagCol.x, tagCol.y, tagCol.z, 0.38f));
        ImGui::PushStyleColor(ImGuiCol_Text, p.text);

        if (ui::Button(label, ui::Tier::Ghost)) OpenFile(c.rel_path, c.start_line);

        ImGui::PopStyleColor(4);

        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s\nlines %d-%d\nretrieved via: %s%s%s",
                              c.rel_path.c_str(), c.start_line, c.end_line,
                              c.source.c_str(),
                              c.symbol_name.empty() ? "" : "\nsymbol: ",
                              c.symbol_name.c_str());
        }

        ImGui::SameLine(0.0f, Metrics::kSpaceXs);
        ImGui::PushStyleColor(ImGuiCol_Text, tagCol);
        ImGui::TextUnformatted(c.source.c_str());
        ImGui::PopStyleColor();

        // Manual wrapping: chips are variable width, so ImGui cannot do it.
        const float nextX = ImGui::GetItemRectMax().x;
        if (i + 1 < msg.citations.size() && nextX < wrapAt - 160.0f) {
            ImGui::SameLine(0.0f, Metrics::kSpaceSm);
        }

        ImGui::PopID();
    }

    PopFontIfPushed();
    ImGui::PopStyleVar(2);
    ImGui::PopTextWrapPos();
}

// ---------------------------------------------------------------------------
// Pinned context
// ---------------------------------------------------------------------------

void CairnPanel::DrawPinnedPanel() {
    if (!show_.pinned) return;
    BeginRegionPanel("Pinned context", &show_.pinned, Region::Sidebar);
    if (conversation_id_.empty()) {
        Caption("Start or select a chat to pin files to it.");
        ImGui::End();
        return;
    }

    Caption("Pinned files are always sent to the model, ahead of retrieved context.");
    ImGui::Spacing();

    if (!code_path_.empty()) {
        const bool already = std::find(pins_.begin(), pins_.end(), code_path_) != pins_.end();
        ImGui::BeginDisabled(already);
        if (ui::Button("Pin the open file", ui::Tier::Ghost)) Client().AddPin(conversation_id_, code_path_);
        ImGui::EndDisabled();
        ImGui::SameLine();
        CaptionStr(already ? code_path_ + " (already pinned)" : code_path_);
    } else {
        Caption("Open a file, or right-click one in Files, to pin it.");
    }

    ImGui::Separator();

    if (pins_.empty()) {
        Caption("Nothing pinned.");
    } else {
        for (size_t i = 0; i < pins_.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ui::SmallButton("Unpin")) Client().RemovePin(conversation_id_, pins_[i]);
            ImGui::SameLine();
            if (ImGui::Selectable(pins_[i].c_str())) OpenFile(pins_[i], 0);
            ImGui::PopID();
        }
    }

    ImGui::End();
}

// ---------------------------------------------------------------------------
// Diff viewer / approval
// ---------------------------------------------------------------------------

void CairnPanel::DrawDiffViewer() {
    if (!show_.proposal) return;
    if (focus_proposal_) { focus_proposal_ = false; ImGui::SetNextWindowFocus(); }
    BeginRegionPanel("Diff viewer", &show_.proposal, Region::Content);
    const Palette& p = CcaPalette();

    if (proposal_files_.empty() && !pending_.active) {
        Caption("No change proposal is open. Ask the assistant to modify code and "
                "the proposed edit will appear here for review.");
        ImGui::End();
        return;
    }

    if (!proposal_summary_.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(proposal_summary_.c_str());
        ImGui::PopTextWrapPos();
    }
    if (!proposal_status_.empty()) {
        CaptionStr("Status: " + proposal_status_ +
                   (pending_.revision_count > 0
                        ? "   revision " + FormatInt(pending_.revision_count)
                        : std::string()));
    }
    if (!proposal_rationale_.empty() && ImGui::CollapsingHeader("Why this change")) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(proposal_rationale_.c_str());
        ImGui::PopTextWrapPos();
    }

    // The decision lives in Chat, next to the message that proposed it - the
    // assistant asked, so the answer belongs in the conversation. This panel is
    // for reading the change, which is the part that needs the room.
    if (pending_.active) {
        PushSmall();
        ImGui::PushStyleColor(ImGuiCol_Text, p.warn);
        ImGui::TextUnformatted("Awaiting your decision - approve, discard or "
                               "request a revision in the Chat panel.");
        ImGui::PopStyleColor();
        PopFontIfPushed();
    } else if (asking_) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
        ImGui::TextUnformatted("Decision sent - the run is resuming.");
        ImGui::PopStyleColor();
    }

    ImGui::Separator();

    if (proposal_files_.empty()) {
        Caption("Fetching the proposed edit...");
        ImGui::End();
        return;
    }

    // --- file selector ----------------------------------------------------
    if (proposal_files_.size() > 1) {
        if (ImGui::BeginTabBar("##propfiles")) {
            for (size_t i = 0; i < proposal_files_.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::BeginTabItem(proposal_files_[i].rel_path.c_str())) {
                    proposal_file_index_ = static_cast<int>(i);
                    ImGui::EndTabItem();
                }
                ImGui::PopID();
            }
            ImGui::EndTabBar();
        }
    }
    if (proposal_file_index_ < 0 ||
        proposal_file_index_ >= static_cast<int>(proposal_files_.size())) {
        proposal_file_index_ = 0;
    }
    const ProposalFile& pf = proposal_files_[proposal_file_index_];

    ImGui::TextUnformatted(pf.rel_path.c_str());
    ImGui::SameLine();
    PushSmall();
    ImGui::PushStyleColor(ImGuiCol_Text, p.add);
    ImGui::Text("+%lld", pf.lines_added);
    ImGui::PopStyleColor();
    ImGui::SameLine(0.0f, Metrics::kSpaceXs);
    ImGui::PushStyleColor(ImGuiCol_Text, p.remove);
    ImGui::Text("-%lld", pf.lines_removed);
    ImGui::PopStyleColor();
    PopFontIfPushed();

    // Side by side reads a rewrite; unified reads a patch. Which one is clearer
    // depends on the change, not on the reader, so this is a toggle rather than
    // a preference: a two-line edit is obvious unified and lost across two
    // panes, and a restructured function is the reverse.
    ImGui::SameLine(0.0f, Metrics::kSpaceLg);
    if (ImGui::Button(diff_unified_mode_ ? "Side-by-side" : "Unified")) {
        diff_unified_mode_ = !diff_unified_mode_;
    }

    if (pf.alignment_skipped) {
        ImGui::PushStyleColor(ImGuiCol_Text, p.warn);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(
            "This file is too large to align line by line, so the two sides are shown "
            "positionally. Use the unified counts above for the real change size.");
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }

    ImGui::Spacing();

    if (diff_unified_mode_) {
        DrawDiffUnified(pf);
        ImGui::End();
        return;
    }

    // Column captions, placed by cursor arithmetic rather than by wrapping each
    // pane in a group - a zero-height BeginChild would swallow the remaining
    // vertical space instead of collapsing.
    {
        const float paneWidth = (ImGui::GetContentRegionAvail().x - Metrics::kSpaceSm) * 0.5f;
        const float startX = ImGui::GetCursorPosX();
        Caption("Current");
        ImGui::SameLine();
        ImGui::SetCursorPosX(startX + paneWidth + Metrics::kSpaceSm);
        Caption("Proposed");
    }

    DrawDiffPane(pf, /*leftSide=*/true, "##diff_left");
    ImGui::SameLine(0.0f, Metrics::kSpaceSm);
    DrawDiffPane(pf, /*leftSide=*/false, "##diff_right");

    ImGui::End();
}

void CairnPanel::DrawDiffUnified(const ProposalFile& pf) {
    // Rendered from the same aligned rows as the split panes, not from the
    // unified hunk the API returns - so the two modes cannot disagree about
    // what changed, and switching between them keeps the same line numbering.
    //
    // A Changed row becomes TWO lines here, `-` then `+`. The split view can
    // show a changed line once because the panes give it two columns; a single
    // column cannot, and showing only the old text - which is what a naive port
    // of this does - silently hides the proposed line in exactly the rows the
    // reader most needs to see.
    const Palette& p = CcaPalette();
    PushMono();
    if (ImGui::BeginChild("##diff_unified", ImVec2(0.0f, 0.0f), 0,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
        const float paneInner  = ImGui::GetContentRegionAvail().x;

        // One entry per rendered line: the row it came from, and which side.
        struct Line { int row; bool right; };
        std::vector<Line> lines;
        lines.reserve(pf.rows.size() + 16);
        for (int i = 0; i < static_cast<int>(pf.rows.size()); ++i) {
            const DiffRow& row = pf.rows[i];
            if (row.kind == DiffKind::Changed) {
                lines.push_back({i, false});
                lines.push_back({i, true});
            } else {
                lines.push_back({i, row.kind == DiffKind::Added});
            }
        }

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(lines.size()), lineHeight);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const Line&    line = lines[i];
                const DiffRow& row  = pf.rows[line.row];
                const ImVec2   pos  = ImGui::GetCursorScreenPos();

                // A changed row is drawn as a removal and an addition, so the
                // colour follows the half being rendered, not the row's kind.
                const bool added   = row.kind == DiffKind::Added ||
                                     (row.kind == DiffKind::Changed && line.right);
                const bool removed = row.kind == DiffKind::Removed ||
                                     (row.kind == DiffKind::Changed && !line.right);

                float  alpha = 0.0f;
                ImVec4 fill  = p.text;
                if (added)        { fill = p.add;    alpha = 0.15f; }
                else if (removed) { fill = p.remove; alpha = 0.15f; }

                if (alpha > 0.0f) {
                    dl->AddRectFilled(pos,
                                      ImVec2(pos.x + (std::max)(paneInner, 1.0f), pos.y + lineHeight),
                                      TintU32(fill, alpha));
                }

                // Both line numbers on an unchanged row; only the side that
                // exists on a changed, added or removed one.
                const int leftNum  = line.right ? 0 : row.left_line;
                const int rightNum = line.right ? row.right_line
                                               : (row.kind == DiffKind::Equal ? row.right_line : 0);
                char lnumBuf[32];
                if (leftNum > 0 && rightNum > 0)
                    std::snprintf(lnumBuf, sizeof(lnumBuf), "%5d %5d", leftNum, rightNum);
                else if (leftNum > 0)
                    std::snprintf(lnumBuf, sizeof(lnumBuf), "%5d      ", leftNum);
                else if (rightNum > 0)
                    std::snprintf(lnumBuf, sizeof(lnumBuf), "      %5d", rightNum);
                else
                    std::snprintf(lnumBuf, sizeof(lnumBuf), "           ");

                ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
                ImGui::TextUnformatted(lnumBuf);
                ImGui::PopStyleColor();
                ImGui::SameLine(0.0f, Metrics::kSpaceSm);

                // The sign carries the meaning in greyscale and on a projector;
                // the tint only repeats it.
                const char* marker    = "  ";
                ImVec4      markerCol = p.textMuted;
                if (added)        { marker = "+ "; markerCol = p.add; }
                else if (removed) { marker = "- "; markerCol = p.remove; }

                ImGui::PushStyleColor(ImGuiCol_Text, markerCol);
                ImGui::TextUnformatted(marker);
                ImGui::PopStyleColor();
                ImGui::SameLine(0.0f, 0.0f);

                const std::string& text = line.right ? row.right : row.left;
                ImGui::TextUnformatted(text.empty() ? " " : text.c_str());
            }
        }
        clipper.End();
    }
    ImGui::EndChild();
    PopFontIfPushed();
}

void CairnPanel::DrawDiffPane(const ProposalFile& pf, bool leftSide, const char* childId) {
    const Palette& p = CcaPalette();
    const int me = leftSide ? 0 : 1;

    const float paneWidth = leftSide
        ? (ImGui::GetContentRegionAvail().x - Metrics::kSpaceSm) * 0.5f
        : ImGui::GetContentRegionAvail().x;

    // Synchronised scroll. Whichever pane the mouse is over becomes the master
    // for that frame; the other has its scroll position set before it begins,
    // which applies on the same frame (SetScrollY would lag by one).
    if (diff_scroll_master_ != me) {
        ImGui::SetNextWindowScroll(ImVec2(-1.0f, diff_scroll_y_));
    }

    PushMono();
    if (ImGui::BeginChild(childId, ImVec2(paneWidth, 0.0f), 0,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows |
                                   ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
            diff_scroll_master_ = me;
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
        const float paneInner  = ImGui::GetContentRegionAvail().x;
        const float gutter     = ImGui::CalcTextSize("000000").x + Metrics::kSpaceSm;

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(pf.rows.size()), lineHeight);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const DiffRow& row = pf.rows[i];
                const int lineNo = leftSide ? row.left_line : row.right_line;
                const std::string& text = leftSide ? row.left : row.right;

                // Low-alpha row fills, not saturated blocks: the code has to stay
                // the most readable thing in the pane.
                float alpha = 0.0f;
                ImVec4 fill = p.add;
                if (row.kind == DiffKind::Changed) {
                    fill = leftSide ? p.remove : p.add;
                    alpha = 0.13f;
                } else if (row.kind == DiffKind::Removed && leftSide) {
                    fill = p.remove;
                    alpha = 0.15f;
                } else if (row.kind == DiffKind::Added && !leftSide) {
                    fill = p.add;
                    alpha = 0.15f;
                } else if ((row.kind == DiffKind::Removed && !leftSide) ||
                           (row.kind == DiffKind::Added && leftSide)) {
                    // The empty half of an insertion/deletion: a very faint
                    // neutral band so the eye can see the two sides are offset.
                    fill = p.textMuted;
                    alpha = 0.05f;
                }

                const ImVec2 pos = ImGui::GetCursorScreenPos();
                if (alpha > 0.0f) {
                    dl->AddRectFilled(pos,
                                      ImVec2(pos.x + std::max(paneInner, 1.0f), pos.y + lineHeight),
                                      TintU32(fill, alpha));
                }

                // Word-level highlight. A whole-line tint says "something here
                // changed"; on a line where one identifier moved, that is most of
                // the review time spent finding it. Trimming the common prefix and
                // suffix leaves exactly the span that differs, drawn a shade
                // stronger than the row behind it.
                const float markerW = ImGui::CalcTextSize("~ ").x;
                const float textX = pos.x + gutter + markerW;
                if (row.kind == DiffKind::Changed && !row.left.empty() && !row.right.empty()) {
                    const std::string& la = row.left;
                    const std::string& rb = row.right;
                    size_t pre = 0;
                    while (pre < la.size() && pre < rb.size() && la[pre] == rb[pre]) ++pre;
                    size_t endL = la.size(), endR = rb.size();
                    while (endL > pre && endR > pre && la[endL - 1] == rb[endR - 1]) { --endL; --endR; }
                    const size_t from = pre;
                    const size_t to   = leftSide ? endL : endR;
                    if (to > from && to <= text.size()) {
                        const std::string head = text.substr(0, from);
                        const std::string mid  = text.substr(from, to - from);
                        const float x0 = textX + ImGui::CalcTextSize(head.c_str()).x;
                        const float w  = ImGui::CalcTextSize(mid.c_str()).x;
                        if (w > 0.0f) {
                            dl->AddRectFilled(ImVec2(x0, pos.y),
                                              ImVec2(x0 + w, pos.y + lineHeight),
                                              TintU32(fill, 0.34f));
                        }
                    }
                }

                // Right-aligned line numbers in a fixed gutter.
                //
                // Both branches must advance the cursor by exactly one text line
                // plus ItemSpacing.y, because that is the row height handed to
                // the clipper. An ImGui::Dummy() here would add its own spacing
                // on top and the blank halves of insertions would grow taller
                // than the numbered rows - which shears the two panes apart and
                // breaks the synchronised scroll.
                if (lineNo > 0) {
                    const std::string num = FormatInt(lineNo);
                    const float numW = ImGui::CalcTextSize(num.c_str()).x;
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                                         std::max(0.0f, gutter - Metrics::kSpaceSm - numW));
                    ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
                    ImGui::TextUnformatted(num.c_str());
                    ImGui::PopStyleColor();
                    ImGui::SameLine(0.0f, Metrics::kSpaceSm);
                } else {
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + gutter);
                }

                // A sign per row, so the change survives being read in greyscale,
                // screenshotted, or by someone who cannot separate the two tints.
                // Colour alone is never the only carrier of meaning here.
                const char* marker = "  ";
                ImVec4 markerCol = p.textMuted;
                if (row.kind == DiffKind::Changed) {
                    marker = "~ ";
                    markerCol = leftSide ? p.remove : p.add;
                } else if (row.kind == DiffKind::Removed && leftSide) {
                    marker = "- "; markerCol = p.remove;
                } else if (row.kind == DiffKind::Added && !leftSide) {
                    marker = "+ "; markerCol = p.add;
                }
                ImGui::PushStyleColor(ImGuiCol_Text, markerCol);
                ImGui::TextUnformatted(marker);
                ImGui::PopStyleColor();
                ImGui::SameLine(0.0f, 0.0f);

                // A single space keeps blank rows the same height as text rows.
                ImGui::TextUnformatted(text.empty() ? " " : text.c_str());
            }
        }
        clipper.End();

        if (diff_scroll_master_ == me) diff_scroll_y_ = ImGui::GetScrollY();
    }
    ImGui::EndChild();
    PopFontIfPushed();
}

// ---------------------------------------------------------------------------
// Trace
// ---------------------------------------------------------------------------

void CairnPanel::DrawGraphPanel() {
    if (!show_.graph) return;
    BeginRegionPanel("Graph", &show_.graph, Region::Content);

    const Palette& p = CcaPalette();
    if (!graph_view_.Empty()) {
        PushSmall();
        ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
        ImGui::TextUnformatted(graph_view_.Title().c_str());
        ImGui::PopStyleColor();
        PopFontIfPushed();
    }

    // Double-click opens the symbol's file, so the picture is a way into the
    // code rather than a thing to look at. Single click selects, which is what
    // the ring marks - selection without navigation, because a graph you cannot
    // point at without being taken somewhere is hard to talk about.
    const std::string activated = graph_view_.Draw(ImGui::GetContentRegionAvail().y);
    if (!activated.empty()) {
        for (const FileEntry& fe : files_) {
            (void)fe;
            break;
        }
        SetStatus("Selected " + activated, false);
    }

    ImGui::End();
}

void CairnPanel::DrawTracePanel() {
    if (!show_.trace) return;
    if (focus_trace_) { focus_trace_ = false; ImGui::SetNextWindowFocus(); }
    BeginRegionPanel("Trace", &show_.trace, Region::Content);
    const Palette& p = CcaPalette();

    if (trace_id_.empty()) {
        Caption("Ask a question, then use Show trace on the answer to see which "
                "tools ran and what they retrieved.");
        ImGui::End();
        return;
    }

    if (!trace_question_.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(trace_question_.c_str());
        ImGui::PopTextWrapPos();
    }
    {
        std::string meta = "intent " + (trace_intent_.empty() ? std::string("unknown") : trace_intent_);
        if (trace_context_tokens_ >= 0) meta += "   context " + FormatInt(trace_context_tokens_) + " tok";
        if (!trace_status_.empty()) meta += "   status " + trace_status_;
        CaptionStr(meta);
    }
    ImGui::SameLine();
    if (ui::SmallButton("Reload")) Client().GetTrace(trace_id_);

    ImGui::Separator();

    if (trace_steps_.empty()) {
        Caption("No steps recorded for this run.");
        ImGui::End();
        return;
    }

    // Resizable/Reorderable/Hideable are what make the header row behave like a
    // real table: drag a border to widen Name, drag a header to move it, or
    // right-click the header to hide a column. Without them the header looks
    // interactive and does nothing, which is worse than no header at all.
    const ImGuiTableFlags tflags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                   ImGuiTableFlags_BordersInnerV |
                                   ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp |
                                   ImGuiTableFlags_Resizable | ImGuiTableFlags_Reorderable |
                                   ImGuiTableFlags_Hideable | ImGuiTableFlags_ContextMenuInBody;
    // Half the remaining height, but never so little that the header plus two
    // rows will not fit - a docked-short Trace panel used to collapse to a
    // header and a sliver.
    const float minTable = ImGui::GetFrameHeight() + ImGui::GetTextLineHeightWithSpacing() * 3.0f;
    const float tableHeight = ImMax(ImGui::GetContentRegionAvail().y * 0.5f, minTable);

    if (ImGui::BeginTable("##tracesteps", 4, tflags, ImVec2(0.0f, tableHeight))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 34.0f);
        ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, 96.0f);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Duration", ImGuiTableColumnFlags_WidthFixed, 84.0f);
        ImGui::TableHeadersRow();

        for (size_t i = 0; i < trace_steps_.size(); ++i) {
            const TraceStep& st = trace_steps_[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();

            if (!st.error.empty()) {
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, TintU32(p.remove, 0.14f));
            }

            ImGui::TableSetColumnIndex(0);
            PushMono();
            TextRightAligned(FormatInt(st.seq));
            PopFontIfPushed();

            ImGui::TableSetColumnIndex(1);
            ImGui::PushStyleColor(ImGuiCol_Text, p.textMuted);
            ImGui::TextUnformatted(st.kind.c_str());
            ImGui::PopStyleColor();

            ImGui::TableSetColumnIndex(2);
            const bool selected = (static_cast<int>(i) == trace_selected_);
            if (ImGui::Selectable(st.name.empty() ? "(unnamed)" : st.name.c_str(), selected,
                                  ImGuiSelectableFlags_SpanAllColumns)) {
                trace_selected_ = static_cast<int>(i);
            }

            ImGui::TableSetColumnIndex(3);
            PushMono();
            TextRightAligned(FormatMs(st.duration_ms));
            PopFontIfPushed();

            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    ImGui::Spacing();

    if (trace_selected_ >= 0 && trace_selected_ < static_cast<int>(trace_steps_.size())) {
        const TraceStep& st = trace_steps_[trace_selected_];
        if (!st.error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, p.remove);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(st.error.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
        if (ImGui::BeginTabBar("##traceio")) {
            if (ImGui::BeginTabItem("Input")) {
                PushMono();
                if (BeginPlainChild("##tin", ImVec2(0.0f, 0.0f),
                                    ImGuiWindowFlags_HorizontalScrollbar)) {
                    ImGui::TextUnformatted(st.input_json.empty() ? "(none)" : st.input_json.c_str());
                }
                ImGui::EndChild();
                PopFontIfPushed();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Output")) {
                PushMono();
                if (BeginPlainChild("##tout", ImVec2(0.0f, 0.0f),
                                    ImGuiWindowFlags_HorizontalScrollbar)) {
                    ImGui::TextUnformatted(st.output_json.empty() ? "(none)" : st.output_json.c_str());
                }
                ImGui::EndChild();
                PopFontIfPushed();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    } else {
        Caption("Select a step to see what went in and what came back.");
    }

    ImGui::End();
}

// ---------------------------------------------------------------------------
// Diff alignment
// ---------------------------------------------------------------------------

std::vector<std::string> CairnPanel::SplitLines(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    cur.reserve(160);
    for (char ch : text) {
        if (ch == '\n') {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(ch);
        }
    }
    if (!cur.empty()) {
        if (cur.back() == '\r') cur.pop_back();
        out.push_back(cur);
    }
    return out;
}

// Align original against proposed with a longest-common-subsequence diff.
//
// Why not use the unified diff the API already returns: a unified hunk tells you
// what changed but not where the *unchanged* lines sit relative to each other,
// so you cannot lay out two synchronised columns from it without reconstructing
// the file anyway. Doing the alignment here is both simpler and exact.
//
// Cost control: common prefix and suffix are trimmed first (which handles the
// usual "three lines changed in a 2000-line file" case in linear time), and the
// remaining DP table is capped. Past the cap the panel falls back to a
// positional pairing and says so, rather than allocating gigabytes.
void CairnPanel::AlignDiff(ProposalFile& pf) {
    pf.rows.clear();
    pf.alignment_skipped = false;

    const std::vector<std::string> A = SplitLines(pf.original_text);
    const std::vector<std::string> B = SplitLines(pf.proposed_text);

    size_t pre = 0;
    while (pre < A.size() && pre < B.size() && A[pre] == B[pre]) ++pre;
    size_t endA = A.size(), endB = B.size();
    while (endA > pre && endB > pre && A[endA - 1] == B[endB - 1]) { --endA; --endB; }

    const size_t n = endA - pre;
    const size_t m = endB - pre;

    // 4M cells of int32 = 16 MB. Comfortably inside any desktop budget and far
    // above the size of any hunk a code-change proposal actually produces.
    const size_t kMaxCells = 4u * 1000u * 1000u;

    std::vector<DiffRow> mid;

    // Divide rather than multiply: on a 32-bit build n * m for two very large
    // texts wraps, the cap check passes, and the dp allocation below wraps too -
    // giving a table far too small for the loop that then writes into it.
    const bool tooBig = (n != 0 && m != 0 && n > kMaxCells / m);

    if (tooBig) {
        pf.alignment_skipped = true;
        const size_t k = std::max(n, m);
        for (size_t i = 0; i < k; ++i) {
            DiffRow r;
            const bool hasL = i < n, hasR = i < m;
            if (hasL) { r.left = A[pre + i]; r.left_line = static_cast<int>(pre + i + 1); }
            if (hasR) { r.right = B[pre + i]; r.right_line = static_cast<int>(pre + i + 1); }
            if (hasL && hasR) r.kind = (r.left == r.right) ? DiffKind::Equal : DiffKind::Changed;
            else if (hasL)    r.kind = DiffKind::Removed;
            else              r.kind = DiffKind::Added;
            mid.push_back(std::move(r));
        }
    } else if (n == 0 || m == 0) {
        for (size_t i = 0; i < n; ++i) {
            DiffRow r;
            r.kind = DiffKind::Removed;
            r.left = A[pre + i];
            r.left_line = static_cast<int>(pre + i + 1);
            mid.push_back(std::move(r));
        }
        for (size_t j = 0; j < m; ++j) {
            DiffRow r;
            r.kind = DiffKind::Added;
            r.right = B[pre + j];
            r.right_line = static_cast<int>(pre + j + 1);
            mid.push_back(std::move(r));
        }
    } else {
        // Classic LCS table, then walk it backwards.
        std::vector<int> dp((n + 1) * (m + 1), 0);
        const size_t stride = m + 1;
        for (size_t i = n; i-- > 0;) {
            for (size_t j = m; j-- > 0;) {
                dp[i * stride + j] = (A[pre + i] == B[pre + j])
                    ? dp[(i + 1) * stride + (j + 1)] + 1
                    : std::max(dp[(i + 1) * stride + j], dp[i * stride + (j + 1)]);
            }
        }
        size_t i = 0, j = 0;
        while (i < n && j < m) {
            if (A[pre + i] == B[pre + j]) {
                DiffRow r;
                r.kind = DiffKind::Equal;
                r.left = A[pre + i];
                r.right = B[pre + j];
                r.left_line = static_cast<int>(pre + i + 1);
                r.right_line = static_cast<int>(pre + j + 1);
                mid.push_back(std::move(r));
                ++i; ++j;
            } else if (dp[(i + 1) * stride + j] >= dp[i * stride + (j + 1)]) {
                DiffRow r;
                r.kind = DiffKind::Removed;
                r.left = A[pre + i];
                r.left_line = static_cast<int>(pre + i + 1);
                mid.push_back(std::move(r));
                ++i;
            } else {
                DiffRow r;
                r.kind = DiffKind::Added;
                r.right = B[pre + j];
                r.right_line = static_cast<int>(pre + j + 1);
                mid.push_back(std::move(r));
                ++j;
            }
        }
        for (; i < n; ++i) {
            DiffRow r;
            r.kind = DiffKind::Removed;
            r.left = A[pre + i];
            r.left_line = static_cast<int>(pre + i + 1);
            mid.push_back(std::move(r));
        }
        for (; j < m; ++j) {
            DiffRow r;
            r.kind = DiffKind::Added;
            r.right = B[pre + j];
            r.right_line = static_cast<int>(pre + j + 1);
            mid.push_back(std::move(r));
        }
    }

    // Pair a run of removals with the run of additions that follows it, so an
    // edited line shows old on the left and new on the right instead of as two
    // rows separated by a gap. This is the single biggest readability win in a
    // side-by-side view.
    std::vector<DiffRow> merged;
    merged.reserve(mid.size());
    for (size_t k = 0; k < mid.size();) {
        if (mid[k].kind != DiffKind::Removed) { merged.push_back(mid[k]); ++k; continue; }
        size_t r0 = k;
        while (k < mid.size() && mid[k].kind == DiffKind::Removed) ++k;
        const size_t r1 = k;
        size_t a0 = k;
        while (k < mid.size() && mid[k].kind == DiffKind::Added) ++k;
        const size_t a1 = k;

        const size_t rc = r1 - r0, ac = a1 - a0;
        const size_t pairs = std::min(rc, ac);
        for (size_t t = 0; t < pairs; ++t) {
            DiffRow r;
            r.kind = DiffKind::Changed;
            r.left = mid[r0 + t].left;
            r.left_line = mid[r0 + t].left_line;
            r.right = mid[a0 + t].right;
            r.right_line = mid[a0 + t].right_line;
            merged.push_back(std::move(r));
        }
        for (size_t t = pairs; t < rc; ++t) merged.push_back(mid[r0 + t]);
        for (size_t t = pairs; t < ac; ++t) merged.push_back(mid[a0 + t]);
    }

    // Reassemble: untouched prefix, the aligned middle, untouched suffix.
    pf.rows.reserve(pre + merged.size() + (A.size() - endA));
    for (size_t i = 0; i < pre; ++i) {
        DiffRow r;
        r.kind = DiffKind::Equal;
        r.left = A[i];
        r.right = B[i];
        r.left_line = static_cast<int>(i + 1);
        r.right_line = static_cast<int>(i + 1);
        pf.rows.push_back(std::move(r));
    }
    for (DiffRow& r : merged) pf.rows.push_back(std::move(r));
    for (size_t i = endA, j = endB; i < A.size() && j < B.size(); ++i, ++j) {
        DiffRow r;
        r.kind = DiffKind::Equal;
        r.left = A[i];
        r.right = B[j];
        r.left_line = static_cast<int>(i + 1);
        r.right_line = static_cast<int>(j + 1);
        pf.rows.push_back(std::move(r));
    }

    // If the API did not give us counts, derive them from the alignment so the
    // header is never blank.
    if (pf.lines_added == 0 && pf.lines_removed == 0) {
        for (const DiffRow& r : pf.rows) {
            if (r.kind == DiffKind::Added) ++pf.lines_added;
            else if (r.kind == DiffKind::Removed) ++pf.lines_removed;
            else if (r.kind == DiffKind::Changed) { ++pf.lines_added; ++pf.lines_removed; }
        }
    }
}

}  // namespace redsquirrel::legacy

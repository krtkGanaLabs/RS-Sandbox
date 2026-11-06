// CairnPanel.h - the entire user interface for the code-analysis client.
//
// EMBEDDING CONTRACT
// ------------------
// CairnPanel::Draw() assumes exactly one thing: that an ImGui context is current
// and that we are between NewFrame() and Render(). It creates no window, loads
// no font, touches no graphics device and runs no frame loop. To embed this in
// an existing ImGui application, delete main.cpp, keep a CairnPanel member alive
// across frames, and call panel.Draw() once per frame.
//
// By default Draw() also creates a full-viewport dockspace so the standalone
// executable has somewhere to dock its panels. A host application that already
// has its own dockspace should call SetOwnsDockspace(false) once at startup;
// the panels will then dock into whatever the host provides.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "imgui.h"

#include "RedSquirrelBridge.h"
#include "GUI_RedSquirrelSettings.h"
#include "GUI_RedSquirrelChat.h"
#include "CairnStyle.h"
#include "CairnGraphView.h"

namespace redsquirrel::legacy {

class CairnPanel {
public:
    CairnPanel();
    explicit CairnPanel(RedSquirrelBridge* bridge);
    ~CairnPanel();

    CairnPanel(const CairnPanel&) = delete;
    CairnPanel& operator=(const CairnPanel&) = delete;

    // Draw every panel for this frame. Call once per frame, from the UI thread.
    void Draw();

    // Draw only the panel content, without the built-in dockspace/menu chrome.
    // This is the embedding entry point for hosts that own their own window
    // frame, dockspace and top-level menus.
    void DrawEmbedded();

    // See the embedding note above.
    void SetOwnsDockspace(bool owns) { owns_dockspace_ = owns; }

    // The standalone executable gets a main menu bar. A host application
    // already has one of its own, so embedding code should turn this off and
    // drive the same actions from its own menus if it wants them.
    void SetOwnsMenuBar(bool owns) { owns_menu_bar_ = owns; }

    // Set by File > Exit. The panel cannot close a window it does not own, so
    // the host loop is expected to check this and break.
    bool WantQuit() const { return quit_requested_; }

    // Rebuild the shipped arrangement on the next frame, discarding collapsed
    // columns and dragged widths as well as the dock tree - all three have to go
    // or the result is not what the user first saw. Same as
    // Window > Restore original window arrangement.
    void ResetLayout() {
        show_        = PanelVisibility();
        left_shown_  = true;
        right_shown_ = true;
        left_frac_   = 0.19f;
        right_frac_  = 0.46f;
        tree_compact_ = false;
        reset_layout_ = true;
    }

    // Lets the host application drive the theme toggle from its own menu.
    void SetTheme(Theme t) { theme_ = t; style_dirty_ = true; }

    // Called by the ImGui settings handler; public because the handler is a set
    // of free functions, which is the shape ImGui's API requires.
    void RegisterSettingsHandler();
    void CaptureChromeSettings();
    void ApplyChromeSettings();
    Theme GetTheme() const { return theme_; }

    // Tell the panel that the host has ImGuiConfigFlags_ViewportsEnable on, so
    // that ApplyViewportStyleFixup() is re-applied after every theme change.
    // Without this the fixup a host applies once at startup is silently undone
    // the first time ApplyCairnStyle() runs.
    void SetViewportsEnabled(bool enabled) { viewports_enabled_ = enabled; style_dirty_ = true; }

private:
    // ---- data mirrors of the API -----------------------------------------
    struct RepoInfo {
        std::string id;          // hex digest from the backend, never numeric
        std::string name;
        std::string root_path;
    };

    struct FileEntry {
        std::string rel_path;
        std::string language;
        long long   size_bytes = 0;
        std::string parse_status;
    };

    // Client-side tree built from the flat /files list.
    struct TreeNode {
        std::string      name;
        bool             is_file = false;
        int              file_index = -1;             // index into files_
        std::map<std::string, int> children;          // name -> node index, sorted
    };

    struct Citation {
        std::string rel_path;
        int         start_line = 0;
        int         end_line = 0;
        std::string symbol_name;
        std::string source;      // pinned | graph | neighbour | lexical
    };

    struct ChatMessage {
        std::string role;        // "user" | "assistant" | "system"
        std::string content;
        std::string intent;
        std::string trace_id;
        std::string proposal_id;
        long long   context_tokens = -1;
        long long   dropped_chunks = -1;
        std::vector<Citation> citations;
        bool        is_error = false;   // locally generated failure notice
        bool        streaming = false;  // still being written by the model
    };

    struct ConversationInfo {
        std::string id;
        std::string title;
    };

    // A suspended change_approval interrupt. This is the state that must
    // survive a client restart: the run lives server-side, so the panel simply
    // re-fetches it rather than trying to persist anything locally.
    struct PendingApproval {
        bool        active = false;
        std::string proposal_id;
        std::string rel_path;
        std::string unified;
        long long   lines_added = 0;
        long long   lines_removed = 0;
        long long   revision_count = 0;
        std::vector<std::string> options;
    };

    // One visual row of the side-by-side diff. Rows are produced by aligning
    // original_text against proposed_text ourselves; the unified diff from the
    // API is only ever used for the summary counts.
    enum class DiffKind { Equal, Added, Removed, Changed };
    struct DiffRow {
        DiffKind kind = DiffKind::Equal;
        int      left_line = 0;    // 1-based, 0 = no line on this side
        int      right_line = 0;
        std::string left;
        std::string right;
    };

    struct ProposalFile {
        std::string rel_path;
        std::string original_text;
        std::string proposed_text;
        long long   lines_added = 0;
        long long   lines_removed = 0;
        std::vector<DiffRow> rows;
        bool        alignment_skipped = false;   // file too large to align
    };

    struct TraceStep {
        long long   seq = 0;
        std::string kind;
        std::string name;
        double      duration_ms = 0.0;
        std::string input_json;
        std::string output_json;
        std::string error;
    };

    // Which panels are on screen. Closing a panel with its title-bar X sets the
    // matching flag false, and the View menu is the only way back - so the flags
    // and the menu have to read from the same place, which is here.
    struct PanelVisibility {
        bool status     = false;
        bool repository = true;
        bool files      = true;
        bool code       = true;
        bool chat       = true;
        // Secondary panels start closed. Everything stays in the Window menu,
        // and the Diff viewer opens itself when a change needs deciding, so a
        // panel is present when it has something to say rather than at boot.
        bool pinned     = false;
        bool proposal   = false;
        bool trace      = false;
        bool graph      = false;
    };

    // ---- chrome -----------------------------------------------------------
    void DrawMenuBar();
    void DrawAboutWindow();
    void BuildDefaultLayout(ImGuiID rootId);
    void DrawEdgeRails();
    void DrawGraphPanel();
    void BuildGraphView(const std::string& queryName);
    // Which of the three regions a panel belongs to. Each gets its own faintly
    // tinted material and its own accent, so a glance tells you where you are.
    enum class Region { Sidebar, Centre, Content };
    void BeginRegionPanel(const char* name, bool* open, Region region);
    static ImVec4 RegionAccent(Region region);
    void SetLeftShown(bool shown);
    void SetRightShown(bool shown);
    static bool IniFileExists();

    // ---- per-panel draw functions ----------------------------------------
    void DrawStatusStrip();
    void DrawRepositoryPanel();
    void DrawFileTreePanel();
    void DrawCodeViewer();
    void DrawChatPanel();
    void DrawPinnedPanel();
    void DrawDiffViewer();
    void DrawTracePanel();

    void DrawTreeNode(int nodeIndex);
    void DrawCitationChips(const ChatMessage& msg, int msgIndex);
    void DrawDiffPane(const ProposalFile& pf, bool leftSide, const char* childId);
    void DrawDiffUnified(const ProposalFile& pf);

    // ---- event handling ---------------------------------------------------
    void PollAndApplyEvents();
    void HandleEvent(const Event& ev);

    // ---- actions ----------------------------------------------------------
    void SelectRepository(const std::string& repoId);
    void SelectConversation(const std::string& id);
    void OpenFile(const std::string& relPath, int jumpLine);
    void SubmitQuestion();
    void SendDecision(const char* decision, const std::string& note);
    void RebuildFileTree();
    void SetStatus(const std::string& text, bool isError);
    void StartNewChat();
    void StartIndexing(bool full);

    // ---- helpers ----------------------------------------------------------
    static std::vector<std::string> SplitLines(const std::string& text);
    static void AlignDiff(ProposalFile& pf);
    // A conversation's display name, derived from the question that opened it.
    static std::string TitleFromQuestion(const std::string& question);

    // ---- state ------------------------------------------------------------
    RedSquirrelBridge client_;
    RedSquirrelBridge* client_ref_ = nullptr;

    // New RedSquirrel parts, hosted here until the new main window replaces this panel.
    void DrawRedSquirrelParts();
    std::unique_ptr<GUI_RedSquirrelThemeRuntime> red_squirrel_theme_;
    std::unique_ptr<GUI_RedSquirrelSettings> red_squirrel_settings_;
    std::unique_ptr<GUI_RedSquirrelChat> red_squirrel_chat_;
    bool show_red_squirrel_chat_ = true;

    bool  owns_dockspace_ = true;
    bool  owns_menu_bar_ = true;
    bool  first_frame_ = true;
    bool  viewports_enabled_ = false;
    Theme theme_ = Theme::Dark;
    bool  style_dirty_ = true;   // apply the theme on the first frame
    bool   settings_registered_ = false;
    GraphView   graph_view_;
    std::string graph_symbol_;   // what the last query was asked about
    std::vector<char> graph_symbol_buf_ = std::vector<char>(192, '\0');
    size_t last_message_count_ = 0;
    double last_message_at_ = 0.0;

    // chrome / layout
    PanelVisibility show_;
    ImGuiID         dockspace_id_ = 0;
    bool            layout_checked_ = false;   // have we decided about first run yet
    bool            reset_layout_ = false;     // rebuild the default layout next frame
    bool            quit_requested_ = false;
    bool            about_open_ = false;
    // One-shot focus requests. Docked as tabs, the Trace and Proposed change
    // panels are invisible behind each other; when one gains content it has to
    // ask for the tab.
    bool            focus_repository_ = false;
    bool            focus_proposal_ = false;
    bool            focus_trace_ = false;
    bool            focus_chat_ = false;

    // health
    Json        health_;
    bool        health_ok_ = false;
    bool        health_pending_ = true;
    std::string health_error_;
    double      last_health_poll_ = -1.0;

    // repositories
    std::vector<RepoInfo> repos_;
    std::string           repo_id_;
    std::string           repo_root_;
    std::vector<char>     repo_path_buf_;
    std::vector<char>     repo_name_buf_;

    // indexing
    Json   index_status_;
    bool   index_running_ = false;
    bool   index_poll_inflight_ = false;   // never queue a second poll behind the first
    double last_index_poll_ = -1.0;

    // files
    std::vector<FileEntry> files_;
    std::vector<TreeNode>  tree_;
    std::vector<char>      file_filter_buf_;
    bool                   files_loading_ = false;

    // code viewer
    std::string              code_path_;
    std::string              code_text_;
    // Writable mirror of code_text_ handed to InputTextMultiline. ImGui takes a
    // char*, and const_casting a std::string's storage would be undefined the
    // moment the ReadOnly flag ever came off.
    std::vector<char>        code_buf_;
    std::vector<std::string> code_lines_;
    // Whether each line begins inside a /* */ block. Precomputed once per file
    // because the viewer is clipped: it draws line 900 without having drawn 899,
    // so a running state carried down the draw loop would be wrong on every
    // scroll jump.
    std::vector<unsigned char> code_in_block_;
    long long                code_total_lines_ = 0;
    long long                code_start_line_ = 1;
    bool                     code_truncated_ = false;
    bool                     code_selectable_ = true;   // InputTextMultiline vs clipper
    int                      pending_jump_line_ = -1;   // applied when content arrives
    int                      scroll_to_line_ = -1;      // applied on the next draw
    int                      highlight_line_ = -1;
    std::vector<char>        goto_line_buf_;
    std::vector<Json>        outline_;

    // conversations
    std::vector<ConversationInfo> conversations_;
    std::string                   conversation_id_;
    std::vector<ChatMessage>      messages_;
    std::vector<char>             chat_input_;
    bool                          asking_ = false;
    bool                          scroll_chat_to_bottom_ = false;
    // The message currently being streamed into, or -1. Held as an index rather
    // than a pointer because messages_ reallocates.
    int                           streaming_index_ = -1;
    std::string                   ask_stage_;   // "Selecting context", ...
    double                        ask_started_ = -1.0;
    // A question typed before any conversation existed. The conversation is
    // created lazily so that it can be named after this text; the question is
    // held here until the backend hands back the new id.
    std::string                   pending_question_;
    // Set by New chat. Suppresses the "nothing selected, take the newest" rule
    // in the conversation-list handler, which would otherwise pull the user
    // straight back into the previous chat.
    bool                          awaiting_new_chat_ = false;

    // pins
    std::vector<std::string> pins_;
    bool tree_compact_  = false;
    bool left_shown_    = true;   // the left column, toggled by the edge rail
    bool right_shown_   = true;   // the code column, same
    // What the right column was showing when it was collapsed, so restoring it
    // gives back the same panels rather than only the Code viewer.
    bool right_saved_trace_    = false;
    bool right_saved_proposal_ = false;
    bool right_saved_status_   = false;
    // Column widths as fractions, captured from the live dock nodes before a
    // collapse rebuilds the layout, so expanding restores the size you dragged
    // rather than the default.
    float   left_frac_  = 0.19f;
    float   right_frac_ = 0.46f;
    ImGuiID left_node_  = 0;
    ImGuiID right_node_ = 0;
    void CaptureColumnFractions();
    bool tree_all_open_ = false;
    bool tree_set_open_ = false;

    // approval / proposal
    PendingApproval           pending_;
    std::string               proposal_id_;
    std::string               proposal_status_;
    std::string               proposal_summary_;
    std::string               proposal_rationale_;
    std::vector<ProposalFile> proposal_files_;
    int                       proposal_file_index_ = 0;
    bool                      revise_open_ = false;
    std::vector<char>         revise_note_buf_;
    bool                      diff_unified_mode_ = false;
    float                     diff_scroll_y_ = 0.0f;
    int                       diff_scroll_master_ = 0;   // 0 = left pane drives

    // trace
    std::string            trace_id_;
    std::string            trace_question_;
    std::string            trace_intent_;
    std::string            trace_status_;
    long long              trace_context_tokens_ = -1;
    std::vector<TraceStep> trace_steps_;
    int                    trace_selected_ = -1;

    // graph
    std::vector<std::string> graph_queries_;
    int                      graph_query_index_ = -1;
    Json                     graph_result_;
    std::string              graph_error_;

    // status line
    std::string status_text_;
    bool        status_is_error_ = false;
    double      status_time_ = -1.0;

    RedSquirrelBridge& Client();
    const RedSquirrelBridge& Client() const;
};

}  // namespace redsquirrel::legacy

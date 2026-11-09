// Drey tests: run ImGui headless (no window, no renderer) and check layout, drawing, links and the policy.

#include "Drey/DreyFeed.h"
#include "Drey/DreyPolicy.h"

#include <gtest/gtest.h>

#include <atomic>
#include <fstream>
#include <thread>

using namespace redsquirrel::drey;

namespace
{
    class HeadlessImGui
    {
    public:
        HeadlessImGui()
        {
            ImGui::CreateContext();
            ImGuiIO& io     = ImGui::GetIO();
            io.DisplaySize  = ImVec2(800.0f, 600.0f);
            io.DeltaTime    = 1.0f / 60.0f;
            io.IniFilename  = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures; // textures are requested, never uploaded
            io.Fonts->AddFontDefault();
        }
        ~HeadlessImGui() { ImGui::DestroyContext(); }

        // Runs one frame with a full-screen window and calls body inside it.
        template <typename Body>
        void Frame(Body&& body)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
            ImGui::Begin("test", nullptr, ImGuiWindowFlags_NoDecoration);
            body();
            ImGui::End();
            ImGui::Render();
        }
    };

    std::filesystem::path MakeTempRoot(const char* name)
    {
        const auto root = std::filesystem::temp_directory_path() / name;
        std::filesystem::create_directories(root / "pages");
        return root;
    }

    int VertexCount()
    {
        int total = 0;
        for (const ImDrawList* drawList : ImGui::GetDrawData()->CmdLists)
        {
            total += drawList->VtxBuffer.Size;
        }
        return total;
    }

    const char* RichPage = R"html(
        <h1>Impact of <code>Axis::Home</code></h1>
        <p>Three callers, <b>one</b> on a worker thread, <i>two</i> on the GUI thread.</p>
        <ul><li>GUI_Axis::OnHome</li><li>MultiAxis::Run</li></ul>
        <ol><li>first</li><li>second</li></ol>
        <table><tr><th>File</th><th>Lines</th></tr><tr><td>Axis.cpp</td><td>412</td></tr></table>
        <pre>void Home();</pre>
        <div style="border:1px solid #888; border-radius:6px; padding:4px; background:linear-gradient(#222,#444)">box</div>
        <script>alert('never runs')</script>)html";
}

// ---- policy ----

TEST(DreyPolicy, RefusesSchemesSharesAndEscapes)
{
    const auto root = MakeTempRoot("drey_policy");
    for (const char* src : { "http://example.com/a.png", "https://x/y.css", "data:image/png;base64,AA",
                             "javascript:alert(1)", "file:///etc/passwd", "//cdn.example.com/a.png",
                             "\\\\server\\share\\a.png", "../../outside.png", "/etc/passwd" })
    {
        EXPECT_FALSE(ResolveLocalResource(src, {}, root).has_value()) << src;
    }
    EXPECT_FALSE(ResolveLocalResource("a.png", {}, {}).has_value()) << "no root, nothing loads";
}

TEST(DreyPolicy, AllowsFilesInsideTheRoot)
{
    const auto root     = MakeTempRoot("drey_policy_ok");
    const auto resolved = ResolveLocalResource("pic.png?v=2", (root / "pages" / "report.html").generic_string(), root);
    ASSERT_TRUE(resolved.has_value());
    EXPECT_EQ(resolved->filename(), "pic.png");
    EXPECT_EQ(resolved->parent_path().filename(), "pages");
    EXPECT_TRUE(ResolveLocalResource("pages/../pic.png", {}, root).has_value());
}

TEST(DreyPolicy, DriveLetterIsNotAScheme)
{
    EXPECT_FALSE(HasScheme("C:\\work\\pic.png"));
    EXPECT_FALSE(HasScheme("pages/a:b.png"));
    EXPECT_TRUE(HasScheme("https://x"));
    EXPECT_TRUE(HasScheme("mailto:a@b"));
}

// ---- cards ----

TEST(DreyCard, LaysOutAndGetsTallerWhenNarrower)
{
    HeadlessImGui imgui;
    DreyHost      host;
    imgui.Frame([&] {
        DreyCard card(host, { "Rich", RichPage, "test", {} }, ThemeCssFromImGui());
        const float wide   = card.LayoutHeight(700.0f);
        const float narrow = card.LayoutHeight(160.0f);
        EXPECT_GT(wide, 100.0f);
        EXPECT_GT(narrow, wide);
    });
}

TEST(DreyCard, DrawsIntoTheWindow)
{
    HeadlessImGui imgui;
    DreyHost      host;
    DreyFeed      feed(host);
    imgui.Frame([] {});
    const int emptyVertices = VertexCount();

    feed.Inject({ "Rich", RichPage, "test", {} });
    imgui.Frame([&] { feed.Draw("feed"); });
    EXPECT_EQ(feed.CardCount(), 1u);
    EXPECT_GT(VertexCount(), emptyVertices + 500);
}

TEST(DreyCard, LinkClickGoesToTheHost)
{
    HeadlessImGui imgui;
    std::string   opened;
    DreyHost      host;
    host.openLink = [&](const std::string& url) { opened = url; };

    DreyCard card(host, { "Links", "<a href='atlas:Axis::Home' style='display:block;height:200px'>Open</a>", "", {} },
                  ThemeCssFromImGui());
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(60.0f, 60.0f);
    imgui.Frame([&] { card.Draw("page", 500.0f); });
    io.AddMouseButtonEvent(0, true);
    imgui.Frame([&] { card.Draw("page", 500.0f); });
    io.AddMouseButtonEvent(0, false);
    imgui.Frame([&] { card.Draw("page", 500.0f); });

    EXPECT_EQ(opened, "atlas:Axis::Home");
}

TEST(DreyCard, LoadsLocalImagesAndBlocksRemoteOnes)
{
    HeadlessImGui imgui;
    const auto    root = MakeTempRoot("drey_images");
    std::ofstream(root / "pages" / "pic.png") << "png";

    int      loads = 0;
    DreyHost host;
    host.resourceRoot = root;
    host.loadImage    = [&](const std::filesystem::path& file) -> std::optional<DreyImage> {
        ++loads;
        EXPECT_EQ(file.filename(), "pic.png");
        return DreyImage{ ImTextureID{ 1 }, 120.0f, 90.0f };
    };

    imgui.Frame([&] {
        DreyCard card(host, { "Images", "<img src='pic.png'><img src='https://example.com/x.png'>", "", root / "pages" },
                      ThemeCssFromImGui());
        EXPECT_GE(card.LayoutHeight(600.0f), 90.0f);
        EXPECT_EQ(card.RefusedResources(), 1);
    });
    EXPECT_EQ(loads, 1);
}

// ---- feed ----

TEST(DreyFeed, InjectFromManyThreadsKeepsTheNewestCards)
{
    HeadlessImGui imgui;
    DreyHost      host;
    DreyFeed      feed(host);

    std::vector<std::jthread> senders;
    for (int sender = 0; sender < 4; ++sender)
    {
        senders.emplace_back([&feed, sender] {
            for (int page = 0; page < 25; ++page)
            {
                feed.Inject({ "Page " + std::to_string(sender * 100 + page), "<p>hello</p>", "agent", {} });
            }
        });
    }
    senders.clear(); // joins

    imgui.Frame([&] { feed.Draw("feed"); });
    EXPECT_EQ(feed.CardCount(), MaxCards);
}

TEST(DreyFeed, OversizedPageBecomesANotice)
{
    HeadlessImGui imgui;
    DreyHost      host;
    DreyFeed      feed(host);
    feed.Inject({ "Huge", std::string(MaxHtmlBytes + 1, 'a'), "", {} });
    imgui.Frame([&] { feed.Draw("feed"); });
    ASSERT_EQ(feed.CardCount(), 1u);
    EXPECT_NE(feed.CardAt(0).Html().find("was not shown"), std::string::npos);
}

TEST(DreyFeed, InjectFileOnlyInsideTheRoot)
{
    const auto root = MakeTempRoot("drey_files");
    std::ofstream(root / "pages" / "report.html") << "<h2>Report</h2>";
    DreyHost host;
    host.resourceRoot = root;
    DreyFeed feed(host);
    EXPECT_TRUE(feed.InjectFile(root / "pages" / "report.html", "rs report"));
    EXPECT_FALSE(feed.InjectFile("/etc/hostname", "outside"));
}

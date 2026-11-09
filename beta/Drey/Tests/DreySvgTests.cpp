// Drey step 2: SVG pictures drawn as shapes, inline <svg> in pages, .svg files, Copy text.

#include "Drey/DreyFeed.h"
#include "Drey/DreySvg.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>

using namespace redsquirrel::drey;

namespace
{
    // What RSCore's graph layout writes (RedSquirrelGraphLayout.cpp), trimmed to two nodes and one edge.
    const char* RedSquirrelMapSvg = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 400 200" font-family="Roboto, Arial, sans-serif" font-size="13">
<rect x="0" y="0" width="400" height="200" fill="#1e1f22"/>
<defs><marker id="arrow" viewBox="0 0 10 10" refX="10" refY="5" markerWidth="7" markerHeight="7" orient="auto"><path d="M0,0 L10,5 L0,10 z" fill="#8a8f98"/></marker></defs>
<path d="M100.0,60.0 Q200.0,20.0 300.0,60.0" fill="none" stroke="#8a8f98" stroke-width="1.5" marker-end="url(#arrow)"/>
<text x="200.0" y="40.0" font-size="10" text-anchor="middle" fill="#8a8f98">calls</text>
<line x1="100.0" y1="140.0" x2="300.0" y2="140.0" stroke="#8a8f98" stroke-width="1.5" stroke-dasharray="4 3" marker-end="url(#arrow)"/>
<rect x="40.0" y="40.0" width="120.0" height="40.0" rx="10" fill="#2b2d31" stroke="#e8623d" stroke-width="2"/>
<text x="100.0" y="64.5" text-anchor="middle" fill="#e8e6e3">Axis::Home</text>
<rect x="240.0" y="40.0" width="120.0" height="40.0" rx="10" fill="#2b2d31" stroke="#8a8f98" stroke-width="1"/>
<text x="300.0" y="64.5" text-anchor="middle" fill="#e8e6e3">StartCommand</text>
</svg>)svg";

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
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
            io.Fonts->AddFontDefault();
        }
        ~HeadlessImGui() { ImGui::DestroyContext(); }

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

    int VertexCount()
    {
        int total = 0;
        for (const ImDrawList* drawList : ImGui::GetDrawData()->CmdLists)
        {
            total += drawList->VtxBuffer.Size;
        }
        return total;
    }
}

TEST(DreySvg, ReadsRedSquirrelsOwnPictures)
{
    const auto svg = DreySvg::Parse(RedSquirrelMapSvg);
    ASSERT_NE(svg, nullptr);
    EXPECT_FLOAT_EQ(svg->Width(), 400.0f);
    EXPECT_FLOAT_EQ(svg->Height(), 200.0f);
    EXPECT_EQ(svg->ShapeCount(), 8u) << "background, curve, label, line, two boxes, two names (the marker is not a shape)";
    EXPECT_EQ(svg->Text(), "calls\nAxis::Home\nStartCommand");
}

TEST(DreySvg, ShapesTransformsAndPaths)
{
    const auto svg = DreySvg::Parse(R"svg(<svg width="100" height="50">
        <g transform="translate(10,5) scale(2)" fill="currentColor" style="stroke: rgb(255, 0, 0); stroke-width: 0.5">
            <circle cx="5" cy="5" r="4"/>
            <polygon points="0,0 10,0 5,8"/>
            <path d="M 0 0 h 10 v 10 H 0 Z M20,0 c 5,5 10,5 15,0 s 10,-5 15,0 A 5 5 0 0 1 60 10"/>
        </g>
        <ellipse cx="80" cy="25" rx="10" ry="5" fill="none" stroke="navy"/>
        <text x="5" y="45" font-weight="bold"><tspan>two</tspan> words</text>
        <script>alert(1)</script><image href="http://x/y.png"/><foreignObject><div>no</div></foreignObject>
    </svg>)svg");
    ASSERT_NE(svg, nullptr);
    EXPECT_EQ(svg->ShapeCount(), 6u) << "circle, polygon, closed square, open curve, ellipse, text";
    EXPECT_EQ(svg->Text(), "two words");
}

TEST(DreySvg, RefusesWhatIsNotSvgAndSurvivesBadData)
{
    EXPECT_EQ(DreySvg::Parse("<html><body/></html>"), nullptr);
    EXPECT_EQ(DreySvg::Parse("<svg"), nullptr);
    EXPECT_EQ(DreySvg::Parse("<svg viewBox=\"0 0 10 10\"></svg>"), nullptr) << "nothing to draw";

    const auto broken = DreySvg::Parse(R"(<svg viewBox="0 0 10 10"><path d="M1,1 L 2 Q nonsense"/><rect width="-5" height="3"/>
        <polyline points="1"/><line x1="0" y1="0" x2="5" y2="5" stroke="#zzz"/></svg>)");
    ASSERT_NE(broken, nullptr) << "keeps what it could read";
    EXPECT_EQ(broken->ShapeCount(), 1u) << "the line; the bad path never reaches a second point, the bad colour leaves no stroke";

    std::string deep = "<svg viewBox=\"0 0 10 10\">";
    for (int level = 0; level < 200; ++level)
    {
        deep += "<g>";
    }
    deep += "<rect width=\"1\" height=\"1\"/>";
    for (int level = 0; level < 200; ++level)
    {
        deep += "</g>";
    }
    deep += "<rect width=\"2\" height=\"2\"/></svg>";
    const auto nested = DreySvg::Parse(deep);
    ASSERT_NE(nested, nullptr);
    EXPECT_EQ(nested->ShapeCount(), 1u) << "nesting deeper than the limit is skipped";
}

TEST(DreySvg, InlineSvgIsLiftedOutOfThePage)
{
    std::vector<std::shared_ptr<DreySvg>> pictures;
    const std::string html = LiftInlineSvgs(
        std::string("<p>Before</p>") + RedSquirrelMapSvg + "<SVG><bad></SVG><p>After</p>", pictures);
    ASSERT_EQ(pictures.size(), 1u);
    EXPECT_NE(html.find("<img src=\"drey-svg:0\""), std::string::npos);
    EXPECT_EQ(html.find("<svg"), std::string::npos);
    EXPECT_EQ(html.find("<SVG"), std::string::npos) << "an SVG that does not parse is dropped";
    EXPECT_NE(html.find("<p>After</p>"), std::string::npos);
}

TEST(DreySvg, CardsDrawInlineAndFileSvgsAndCopyTheirText)
{
    HeadlessImGui imgui;
    const auto    root = std::filesystem::temp_directory_path() / "drey_svg";
    std::filesystem::create_directories(root / "pages");
    std::ofstream(root / "pages" / "map.svg") << RedSquirrelMapSvg;

    int      textureLoads = 0;
    DreyHost host;
    host.resourceRoot = root;
    host.loadImage    = [&](const std::filesystem::path&) -> std::optional<DreyImage> {
        ++textureLoads;
        return std::nullopt;
    };
    DreyFeed feed(host);

    DreyFeed plainFeed(host);
    plainFeed.Inject({ "Inline", "<h2>Call flow</h2><p>Two callers.</p>", "agent", {} });
    imgui.Frame([&] { plainFeed.Draw("feed"); });
    const int textOnlyVertices = VertexCount();

    feed.Inject({ "Inline", std::string("<h2>Call flow</h2>") + RedSquirrelMapSvg + "<p>Two callers.</p>", "agent", {} });
    feed.Inject({ "File", "<p>From a file:</p><img src=\"map.svg\"><img src=\"../../outside.svg\">", "rs report", root / "pages" });
    imgui.Frame([&] { feed.Draw("feed"); });

    ASSERT_EQ(feed.CardCount(), 2u);
    EXPECT_EQ(textureLoads, 0) << "SVGs are drawn as shapes, never handed to the texture loader";
    EXPECT_EQ(feed.CardAt(1).RefusedResources(), 1) << "the file outside the root";
    EXPECT_GT(VertexCount(), textOnlyVertices + 400) << "the pictures add their boxes, lines and labels";

    const std::string text = feed.CardAt(0).PlainText();
    EXPECT_NE(text.find("Call flow"), std::string::npos);
    EXPECT_NE(text.find("Two callers."), std::string::npos);
    EXPECT_NE(text.find("[picture]\ncalls\nAxis::Home\nStartCommand"), std::string::npos) << text;
}

TEST(DreySvg, PictureKeepsItsProportionsInANarrowCard)
{
    HeadlessImGui imgui;
    DreyHost      host;
    imgui.Frame([&] {
        DreyCard card(host, { "Map", RedSquirrelMapSvg, "", {} }, ThemeCssFromImGui());
        const float wide   = card.LayoutHeight(700.0f);
        const float narrow = card.LayoutHeight(200.0f);
        EXPECT_GE(wide, 200.0f) << "natural size: 400 x 200";
        EXPECT_LT(narrow, wide) << "max-width:100% shrinks it with its proportions";
        EXPECT_GE(narrow, 95.0f);
    });
}

namespace
{
    // Draws a picture on a fresh draw list and gives back the colours of the vertices it added.
    std::vector<ImU32> DrawnColours(const std::string& svgText)
    {
        const auto svg = DreySvg::Parse(svgText);
        if (!svg)
        {
            return {};
        }
        ImDrawList* drawList = ImGui::GetForegroundDrawList();
        const int   before   = drawList->VtxBuffer.Size;
        svg->Draw(drawList, ImVec2(0, 0), ImVec2(400, 200), DreyFonts{}, IM_COL32(255, 255, 255, 255));
        std::vector<ImU32> colours;
        for (int index = before; index < drawList->VtxBuffer.Size; ++index)
        {
            colours.push_back(drawList->VtxBuffer[index].col);
        }
        return colours;
    }

    std::size_t CountColour(const std::vector<ImU32>& colours, ImU32 colour)
    {
        return static_cast<std::size_t>(std::count(colours.begin(), colours.end(), colour));
    }
}

TEST(DreySvg, ArrowheadsDrawWhereverTheMarkerIsAndHoweverItIsWritten)
{
    HeadlessImGui imgui;
    imgui.Frame([] {
        const std::string line   = R"s(<line x1="10" y1="25" x2="90" y2="25" stroke="#00ff00" )s";
        const std::string marker = R"s(<marker id="a" markerWidth="6"><path d="M0,0 L10,5 L0,10 z" fill="#ff0000"/></marker>)s";
        const ImU32       red    = IM_COL32(255, 0, 0, 255);
        const ImU32       green  = IM_COL32(0, 255, 0, 255);
        const auto        svg    = [](const std::string& body) { return "<svg viewBox=\"0 0 100 50\">" + body + "</svg>"; };

        const std::size_t before = CountColour(DrawnColours(svg("<defs>" + marker + "</defs>" + line + R"s(marker-end="url(#a)"/>)s")), red);
        const std::size_t after  = CountColour(DrawnColours(svg(line + R"s(marker-end="url(#a)"/><defs>)s" + marker + "</defs>")), red);
        EXPECT_EQ(before, 3u) << "one filled triangle in the marker's colour";
        EXPECT_EQ(after, before) << "a marker defined after the line draws the same";

        EXPECT_EQ(CountColour(DrawnColours(svg(line + R"s(marker-end="url('#a')"/>)s" + marker)), red), 3u) << "quoted url";
        EXPECT_EQ(CountColour(DrawnColours(svg(line + R"s(style="marker-end: url( &quot;#a&quot; )"/>)s" + marker)), red), 3u) << "in style";

        const std::string contextMarker = R"s(<marker id="c"><path d="M0,0 L10,5 L0,10 z" fill="context-stroke"/></marker>)s";
        const auto        context       = DrawnColours(svg(line + R"s(marker-end="url(#c)"/>)s" + contextMarker));
        EXPECT_EQ(CountColour(context, IM_COL32(0, 0, 0, 255)), 0u) << "never black on a dark page";
        EXPECT_GE(CountColour(context, green), 3u) << "context-stroke takes the line's colour";

        const std::string outerFill = R"s(<marker id="o" fill="#ff0000"><g><path d="M0,0 L10,5 L0,10 z"/></g></marker>)s";
        EXPECT_EQ(CountColour(DrawnColours(svg(line + R"s(marker-end="url(#o)"/>)s" + outerFill)), red), 3u) << "fill on the marker itself";

        EXPECT_EQ(CountColour(DrawnColours(svg(line + R"s(marker-start="url(#a)" marker-end="url(#a)"/>)s" + marker)), red), 6u)
            << "an arrow at both ends";
    });
}

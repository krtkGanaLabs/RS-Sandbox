// Renders GraphView against a synthetic call hierarchy shaped like a real one:
// a seed, a wide first ring, and a couple of deep chains. Enough to judge
// whether the layout separates, whether labels collide, and whether depth reads.
#include "imgui.h"
#include "imgui_internal.h"
#include "CairnGraphView.h"
#include "CairnStyle.h"
#include "CairnMotion.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace { int W = 1180, H = 760; std::vector<unsigned char> g_pixels;
#include "raster.inc"
}

int main(int argc, char** argv) {
    const std::string theme_arg = argc > 1 ? argv[1] : "dark";
    const std::string out = argc > 2 ? argv[2] : "graph.raw";
    redsquirrel::legacy::Theme theme = redsquirrel::legacy::Theme::Dark;
    if (theme_arg == "midnight") theme = redsquirrel::legacy::Theme::Midnight;
    if (theme_arg == "light")    theme = redsquirrel::legacy::Theme::Light;

    IMGUI_CHECKVERSION(); ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* t; int tw, th; io.Fonts->GetTexDataAsRGBA32(&t,&tw,&th);
    io.Fonts->SetTexID((ImTextureID)(intptr_t)1);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.DisplaySize = ImVec2((float)W,(float)H);
    redsquirrel::legacy::ApplyCairnStyle(ImGui::GetStyle(), theme);
    const redsquirrel::legacy::Palette& p = redsquirrel::legacy::CcaPalette();

    std::vector<redsquirrel::legacy::GraphNode> nodes;
    std::vector<redsquirrel::legacy::GraphEdge> edges;
    auto add = [&](const char* q, const char* f, int line, int dist, bool seed=false) {
        redsquirrel::legacy::GraphNode n; n.qualified_name=q; n.rel_path=f; n.start_line=line;
        n.distance=dist; n.seed=seed; nodes.push_back(n); return (int)nodes.size()-1;
    };
    const int seed = add("minisched::Logger::info", "src/logger.cpp", 47, 0, true);
    const char* ring1[] = {"minisched::Scheduler::submit","minisched::Scheduler::runOne",
                           "minisched::Queue::push","minisched::Task::execute",
                           "minisched::PrintTask::run","minisched::RetryTask::run",
                           "minisched::Scheduler::stop"};
    std::vector<int> r1;
    for (int i = 0; i < 7; ++i) r1.push_back(add(ring1[i], "src/scheduler.cpp", 12 + i*9, 1));
    const char* ring2[] = {"minisched::Scheduler::drain","minisched::Queue::pop",
                           "minisched::Task::retry","main","minisched::makeDefaultScheduler"};
    std::vector<int> r2;
    for (int i = 0; i < 5; ++i) r2.push_back(add(ring2[i], "src/main.cpp", 20 + i*7, 2));
    const int deep = add("minisched::detail::flushAll", "src/queue.cpp", 88, 3);

    auto link = [&](int a, int b, float c){ redsquirrel::legacy::GraphEdge e; e.src=a; e.dst=b; e.confidence=c; edges.push_back(e); };
    for (size_t i = 0; i < r1.size(); ++i) link(seed, r1[i], i % 3 == 0 ? 0.55f : 1.0f);
    for (size_t i = 0; i < r2.size(); ++i) link(r1[i % r1.size()], r2[i], i % 2 ? 0.85f : 1.0f);
    link(r2[0], deep, 0.35f);
    link(r2[3], r1[0], 1.0f);

    redsquirrel::legacy::GraphView view;
    view.SetGraph(nodes, edges, "call_hierarchy_in  -  minisched::Logger::info");

    for (int i = 0; i < 400; ++i) {          // let the simulation settle
        io.DeltaTime = 1.0f/60.0f;
        ImGui::NewFrame(); redsquirrel::legacy::motion::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0,0)); ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("##g", nullptr, ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
        view.Draw(ImGui::GetContentRegionAvail().y);
        ImGui::End(); ImGui::Render();
    }

    g_pixels.assign((size_t)W*H*4,0);
    for (int i=0;i<W*H;++i){ g_pixels[i*4+0]=(unsigned char)(p.background.x*255);
        g_pixels[i*4+1]=(unsigned char)(p.background.y*255);
        g_pixels[i*4+2]=(unsigned char)(p.background.z*255); g_pixels[i*4+3]=255; }
    io.DeltaTime=1.0f/60.0f;
    ImGui::NewFrame(); redsquirrel::legacy::motion::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0,0)); ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##g", nullptr, ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
    view.Draw(ImGui::GetContentRegionAvail().y);
    ImGui::End(); ImGui::Render();
    Rasterize(ImGui::GetDrawData());

    FILE* f=std::fopen(out.c_str(),"wb"); std::fwrite(g_pixels.data(),1,g_pixels.size(),f); std::fclose(f);
    std::printf("%s %dx%d\n", out.c_str(), W, H);
    return 0;
}

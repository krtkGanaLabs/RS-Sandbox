#include "CairnGraphView.h"

#include "CairnMotion.h"
#include "CairnStyle.h"

#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace redsquirrel::legacy {
namespace {

constexpr float kRepulsion   = 16000.0f;
constexpr float kSpring      = 0.038f;
constexpr float kSpringLen   = 155.0f;
constexpr float kCentrePull  = 0.0016f;
constexpr float kDamping     = 0.86f;
constexpr float kCooling     = 0.992f;
constexpr float kNodeRadius  = 5.5f;

ImVec4 DistanceColour(const Palette& p, int distance, bool seed) {
    if (seed) return p.accent;
    const float t = std::min(1.0f, distance / 4.0f);
    return ImVec4(p.text.x + (p.textMuted.x - p.text.x) * t,
                  p.text.y + (p.textMuted.y - p.text.y) * t,
                  p.text.z + (p.textMuted.z - p.text.z) * t, 1.0f);
}

const char* ShortName(const std::string& qualified) {
    const size_t at = qualified.rfind("::");
    return at == std::string::npos ? qualified.c_str() : qualified.c_str() + at + 2;
}

}  // namespace

void GraphView::Clear() {
    nodes_.clear();
    edges_.clear();
    title_.clear();
    selected_.clear();
    hover_ = -1;
}

void GraphView::SetGraph(std::vector<GraphNode> nodes, std::vector<GraphEdge> edges,
                         const std::string& title) {
    nodes_ = std::move(nodes);
    edges_ = std::move(edges);
    title_ = title;
    hover_ = -1;
    pan_ = ImVec2(0.0f, 0.0f);
    zoom_ = 1.0f;
    energy_ = 1.0f;
    user_zoomed_ = false;

    int per_ring[8] = {0};
    for (const GraphNode& n : nodes_) {
        const int d = std::clamp(n.distance, 0, 7);
        per_ring[d]++;
    }
    int placed[8] = {0};
    for (GraphNode& n : nodes_) {
        const int d = std::clamp(n.distance, 0, 7);
        const float count = std::max(1, per_ring[d]);
        const float angle = (placed[d]++ / count) * 6.2831853f + d * 0.7f;
        const float radius = d == 0 ? 0.0f : 90.0f + d * 66.0f;
        n.pos = ImVec2(std::cos(angle) * radius, std::sin(angle) * radius);
        n.vel = ImVec2(0.0f, 0.0f);
    }
}

void GraphView::Step(float dt, const ImVec2& centre) {
    (void)centre;
    if (energy_ < 0.02f) return;
    const int n = static_cast<int>(nodes_.size());
    const float scale = std::min(dt * 60.0f, 2.0f);

    for (int i = 0; i < n; ++i) {
        ImVec2 force(0.0f, 0.0f);
        for (int j = 0; j < n; ++j) {
            if (i == j) continue;
            float dx = nodes_[i].pos.x - nodes_[j].pos.x;
            float dy = nodes_[i].pos.y - nodes_[j].pos.y;
            float d2 = dx * dx + dy * dy;
            if (d2 < 1.0f) { dx = (i % 7) - 3.0f; dy = (j % 5) - 2.0f; d2 = 12.0f; }
            const float inv = kRepulsion / d2;
            const float d = std::sqrt(d2);
            force.x += dx / d * inv;
            force.y += dy / d * inv;
        }
        force.x -= nodes_[i].pos.x * kCentrePull * 100.0f;
        force.y -= nodes_[i].pos.y * kCentrePull * 100.0f;
        nodes_[i].vel.x = (nodes_[i].vel.x + force.x * 0.0008f * scale) * kDamping;
        nodes_[i].vel.y = (nodes_[i].vel.y + force.y * 0.0008f * scale) * kDamping;
    }

    for (const GraphEdge& e : edges_) {
        if (e.src < 0 || e.dst < 0 || e.src >= n || e.dst >= n) continue;
        const float dx = nodes_[e.dst].pos.x - nodes_[e.src].pos.x;
        const float dy = nodes_[e.dst].pos.y - nodes_[e.src].pos.y;
        const float d = std::max(1.0f, std::sqrt(dx * dx + dy * dy));
        const float pull = (d - kSpringLen) * kSpring * e.confidence * scale;
        const float fx = dx / d * pull, fy = dy / d * pull;
        nodes_[e.src].vel.x += fx; nodes_[e.src].vel.y += fy;
        nodes_[e.dst].vel.x -= fx; nodes_[e.dst].vel.y -= fy;
    }

    float moved = 0.0f;
    for (GraphNode& node : nodes_) {
        if (node.seed) { node.vel = ImVec2(0.0f, 0.0f); node.pos = ImVec2(0.0f, 0.0f); continue; }
        node.pos.x += node.vel.x;
        node.pos.y += node.vel.y;
        moved += std::fabs(node.vel.x) + std::fabs(node.vel.y);
    }
    energy_ = std::min(energy_ * kCooling, moved / std::max(1.0f, (float)n));
}

std::string GraphView::Draw(float height) {
    const Palette& p = CcaPalette();
    std::string activated;

    ImGui::BeginChild("##graphview", ImVec2(0.0f, height), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size = ImGui::GetContentRegionAvail();
    const ImVec2 centre(origin.x + size.x * 0.5f, origin.y + size.y * 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    if (nodes_.empty()) {
        const char* msg = "Run a graph query to see it here.";
        const ImVec2 ts = ImGui::CalcTextSize(msg);
        dl->AddText(ImVec2(centre.x - ts.x * 0.5f, centre.y - ts.y * 0.5f),
                    ImGui::GetColorU32(p.textMuted), msg);
        ImGui::EndChild();
        return activated;
    }

    ImGui::InvisibleButton("##graphsurface", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool surface_hovered = ImGui::IsItemHovered();
    if (surface_hovered && ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
        const ImVec2 d = ImGui::GetIO().MouseDelta;
        pan_.x += d.x; pan_.y += d.y;
    }
    if (surface_hovered && ImGui::GetIO().MouseWheel != 0.0f) {
        zoom_ = std::clamp(zoom_ * (1.0f + ImGui::GetIO().MouseWheel * 0.12f), 0.25f, 3.0f);
        user_zoomed_ = true;
    }

    Step(ImGui::GetIO().DeltaTime, centre);

    if (!user_zoomed_ && energy_ > 0.02f) {
        float ex = 1.0f, ey = 1.0f;
        for (const GraphNode& n : nodes_) {
            ex = std::max(ex, std::fabs(n.pos.x));
            ey = std::max(ey, std::fabs(n.pos.y));
        }
        const float want = std::min((size.x * 0.42f) / ex, (size.y * 0.40f) / ey);
        zoom_ = std::clamp(want, 0.25f, 1.6f);
    }

    auto to_screen = [&](const ImVec2& v) {
        return ImVec2(centre.x + pan_.x + v.x * zoom_, centre.y + pan_.y + v.y * zoom_);
    };

    // Edges first, so nodes sit on top of them.
    for (const GraphEdge& e : edges_) {
        if (e.src < 0 || e.dst < 0 ||
            e.src >= (int)nodes_.size() || e.dst >= (int)nodes_.size()) continue;
        const ImVec2 a = to_screen(nodes_[e.src].pos);
        const ImVec2 b = to_screen(nodes_[e.dst].pos);
        const bool lit = (hover_ == e.src || hover_ == e.dst);
        const float alpha = (0.16f + 0.52f * e.confidence) * (lit ? 1.8f : 1.0f);
        dl->AddLine(a, b, TintU32(lit ? p.accent : p.border, std::min(alpha, 1.0f)),
                    lit ? 1.8f : 1.1f);
        const ImVec2 mid(a.x + (b.x - a.x) * 0.72f, a.y + (b.y - a.y) * 0.72f);
        dl->AddCircleFilled(mid, lit ? 2.4f : 1.7f,
                            TintU32(lit ? p.accent : p.textMuted, std::min(alpha + 0.15f, 1.0f)));
    }

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    int new_hover = -1;
    for (int i = 0; i < (int)nodes_.size(); ++i) {
        const GraphNode& node = nodes_[i];
        const ImVec2 at = to_screen(node.pos);
        const float r = (node.seed ? kNodeRadius * 1.7f : kNodeRadius) * std::sqrt(zoom_);
        const float dx = mouse.x - at.x, dy = mouse.y - at.y;
        const bool hot = surface_hovered && (dx * dx + dy * dy) < (r + 6.0f) * (r + 6.0f);
        if (hot) new_hover = i;

        const ImVec4 col = DistanceColour(p, node.distance, node.seed);
        if (node.seed) dl->AddCircle(at, r + 4.0f, TintU32(p.accent, 0.45f), 0, 1.4f);
        dl->AddCircleFilled(at, r, ImGui::GetColorU32(col));
        if (hot || node.qualified_name == selected_) {
            dl->AddCircle(at, r + 3.5f, TintU32(p.accent, 0.95f), 0, 1.8f);
        }

        // Labels only where they can be read: the seed, the hovered node, and
        // everything at one hop. Labelling all of them is how these views turn
        // into unreadable hairballs.
        if (node.seed || hot || node.distance <= 1 || zoom_ > 1.6f) {
            const char* text = node.seed || hot ? node.qualified_name.c_str()
                                                : ShortName(node.qualified_name);
            dl->AddText(ImVec2(at.x + r + 5.0f, at.y - ImGui::GetTextLineHeight() * 0.5f),
                        TintU32(col, hot ? 1.0f : 0.75f), text);
        }
        if (hot) {
            ImGui::SetTooltip("%s\n%s:%d\n%d hop(s) from the seed",
                              node.qualified_name.c_str(),
                              node.rel_path.empty() ? "(unknown file)" : node.rel_path.c_str(),
                              node.start_line, node.distance);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) selected_ = node.qualified_name;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) activated = node.qualified_name;
        }
    }
    hover_ = new_hover;

    // Legend, bottom left, small and permanent: a picture whose encoding you
    // have to guess is a decoration.
    {
        char line[160];
        std::snprintf(line, sizeof(line),
                      "%d nodes  %d edges   -   brightness = hops from seed, "
                      "line opacity = confidence   -   drag right button to pan, wheel to zoom",
                      (int)nodes_.size(), (int)edges_.size());
        dl->AddText(ImVec2(origin.x + 8.0f, origin.y + size.y - ImGui::GetTextLineHeight() - 6.0f),
                    ImGui::GetColorU32(p.textMuted), line);
    }

    ImGui::EndChild();
    return activated;
}

}  // namespace redsquirrel::legacy

// Force-directed graph view for the code graph.
//
// The graph has been queryable since the first release and only ever readable as
// a table. A call hierarchy printed as indented rows tells you what calls what;
// it does not tell you that eleven of those calls converge on one function, or
// that a subsystem hangs off a single edge. Those are the questions a picture
// answers and a list cannot.
//
// Deliberately NOT a general graph library. It draws what the named queries
// return - call_hierarchy_in/out, neighbourhood, impact_of_file - which are all
// small, bounded results (MAX_CALL_DEPTH = 4, always a LIMIT). A layout that
// only ever sees a few hundred nodes can use the simplest algorithm that looks
// right, and re-running it every frame is cheaper than caching it.
#pragma once

#include "imgui.h"

#include <string>
#include <vector>

namespace redsquirrel::legacy {

struct GraphNode {
    std::string qualified_name;
    std::string rel_path;
    int   start_line = 0;
    int   distance = 0;          // hops from the seed; drives colour and ring
    ImVec2 pos{0.0f, 0.0f};
    ImVec2 vel{0.0f, 0.0f};
    bool  seed = false;
    bool  placed = false;
};

struct GraphEdge {
    int src = 0;
    int dst = 0;
    float confidence = 1.0f;
};

// One view over one query result. Owns its layout state, so panning, zoom and
// the simulation survive between frames without the panel knowing about any of it.
class GraphView {
public:
    // Replaces the contents and restarts the layout. Rows are the raw dicts the
    // graph queries return, already parsed into these two vectors by the caller.
    void SetGraph(std::vector<GraphNode> nodes, std::vector<GraphEdge> edges,
                  const std::string& title);
    void Clear();

    bool Empty() const { return nodes_.empty(); }
    const std::string& Title() const { return title_; }

    // Draws into the current window's content region and returns the qualified
    // name of a node that was double-clicked, or an empty string.
    std::string Draw(float height);

    const std::string& Selected() const { return selected_; }

private:
    void Step(float dt, const ImVec2& centre);

    std::vector<GraphNode> nodes_;
    std::vector<GraphEdge> edges_;
    std::string title_;
    std::string selected_;
    ImVec2 pan_{0.0f, 0.0f};
    float  zoom_ = 1.0f;
    float  energy_ = 1.0f;       // simulation cools; 0 means settled
    bool   user_zoomed_ = false; // stop auto-fitting once the user has a view
    int    hover_ = -1;
};

}  // namespace redsquirrel::legacy

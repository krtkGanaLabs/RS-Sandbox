#include "CairnMotion.h"

#include <cmath>
#include <unordered_map>

namespace redsquirrel::legacy::motion {
namespace {

struct Value {
    float current = 0.0f;
    float target  = 0.0f;
    bool  seeded  = false;
    int   touched = 0;
};

struct Ramp {
    unsigned long long token = 0;
    double started = -1.0;
    bool   seeded  = false;
    int    touched = 0;
};

std::unordered_map<ImGuiID, Value> g_values;
std::unordered_map<ImGuiID, Ramp>  g_ramps;
int   g_frame = 0;
float g_dt    = 1.0f / 60.0f;

// Frame-rate independence. `speed` is expressed per 60fps frame because that is
// how it is reasoned about while tuning; this converts it to the actual step for
// however long this frame took. Without it the same constant would feel twice as
// fast on a 120Hz display and animations would stutter under load.
float StepFor(float speed) {
    const float per_frame = speed < 0.0f ? 0.0f : (speed > 1.0f ? 1.0f : speed);
    if (per_frame <= 0.0f) return 0.0f;
    if (per_frame >= 1.0f) return 1.0f;
    const float frames = g_dt * 60.0f;
    return 1.0f - std::pow(1.0f - per_frame, frames);
}

}  // namespace

void NewFrame() {
    ++g_frame;
    const float dt = ImGui::GetIO().DeltaTime;
    // A hitch - a stalled frame, a resize, a debugger pause - must not teleport
    // every animation to its target. Clamped, a long frame is just a big step.
    g_dt = (dt > 0.0f && dt < 0.25f) ? dt : (1.0f / 60.0f);

    // Drop anything nothing asked about for a while. Panels come and go and
    // their ids go with them; without this the maps grow for the whole session.
    if ((g_frame % 600) == 0) {
        for (auto it = g_values.begin(); it != g_values.end();)
            it = (g_frame - it->second.touched > 600) ? g_values.erase(it) : ++it;
        for (auto it = g_ramps.begin(); it != g_ramps.end();)
            it = (g_frame - it->second.touched > 600) ? g_ramps.erase(it) : ++it;
    }
}

float Approach(ImGuiID id, float target, float speed) {
    Value& v = g_values[id];
    v.touched = g_frame;
    v.target = target;
    if (!v.seeded) {
        // First sight of this id starts AT the target, so a panel opening for
        // the first time is not animated in from zero - only later changes are.
        v.seeded = true;
        v.current = target;
        return v.current;
    }
    v.current += (target - v.current) * StepFor(speed);
    if (std::fabs(target - v.current) < 0.0005f) v.current = target;
    return v.current;
}

ImVec4 ApproachColor(ImGuiID id, const ImVec4& target, float speed) {
    return ImVec4(Approach(id + 1u, target.x, speed),
                  Approach(id + 2u, target.y, speed),
                  Approach(id + 3u, target.z, speed),
                  Approach(id + 4u, target.w, speed));
}

float Pulse(ImGuiID id, unsigned long long token, float seconds) {
    Ramp& r = g_ramps[id];
    r.touched = g_frame;
    if (!r.seeded) {
        // Do not fire on the frame a panel first appears: everything is new
        // then, and a UI that flashes on open is a UI people learn to ignore.
        r.seeded = true;
        r.token = token;
        return 0.0f;
    }
    if (token != r.token) {
        r.token = token;
        r.started = ImGui::GetTime();
    }
    if (r.started < 0.0) return 0.0f;
    const float elapsed = static_cast<float>(ImGui::GetTime() - r.started);
    if (elapsed >= seconds) { r.started = -1.0; return 0.0f; }
    return 1.0f - EaseOut(elapsed / seconds);
}

bool InFlight(ImGuiID id, float epsilon) {
    const auto it = g_values.find(id);
    if (it == g_values.end()) return false;
    return std::fabs(it->second.target - it->second.current) > epsilon;
}

}  // namespace redsquirrel::legacy::motion

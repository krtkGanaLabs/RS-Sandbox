#pragma once

// RS Guard: one check for every remote command before APACE runs it.
//
// No model, no network, no index, no threads of its own, no rule files read at run time.
// The host (APACEApp) calls Check() from the remote-control pump on the GUI thread, gives it the
// machine state, and sends the reply text for anything not allowed. Approvals come from a person
// at the machine through Approve() / Reject(). Records go to a sink (GEAR's logger, APACE's log).

#include "RSGuardVerbTable.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace redsquirrel::guard
{
    enum class Verdict : std::uint8_t
    {
        Allow,
        Ask,
        Refuse,
    };

    enum class GuardMode : std::uint8_t
    {
        LogOnly, // records what it would do, always allows
        Enforce,
    };

    // What the host knows at the moment of the call. Read on the GUI thread, so no locking needed.
    struct MachineState
    {
        bool globalSimulation = false; // the whole machine is simulated
        bool executionActive  = false; // a process is running
        bool armed            = false; // a person armed remote motion at the machine

        // Per-axis simulation; empty means "use globalSimulation".
        std::function<bool(std::string_view axis)> isAxisSimulated;

        // Folders file paths may point into; relative paths start at workingFolder.
        std::vector<std::filesystem::path> allowedFolders;
        std::filesystem::path              workingFolder;
    };

    struct Decision
    {
        Verdict       verdict     = Verdict::Refuse; // what the host must do
        Verdict       ruleVerdict = Verdict::Refuse; // what the rules say (differs in log-only mode)
        VerbClass     verbClass   = VerbClass::Refuse;
        std::string   verb;
        std::string   reason;
        std::uint64_t approvalId = 0; // set when a person is asked
    };

    struct GuardRecord
    {
        std::string time; // UTC, ISO 8601
        std::string client;
        std::string line; // cut to 200 characters
        std::string verb;
        std::string verbClass;
        std::string ruleVerdict;
        std::string verdict;
        std::string reason;
        std::string mode;
        std::string table; // verb table source hash
    };

    struct PendingApproval
    {
        std::uint64_t id = 0;
        std::string   client;
        std::string   line;
        std::string   reason;
    };

    enum class LightColour : std::uint8_t
    {
        Green,
        Yellow,
        Red,
    };

    struct LightState
    {
        LightColour              colour = LightColour::Green;
        std::string              headline;
        std::vector<std::string> recentLines; // newest last
    };

    // The rules alone: no approvals, no log. RedSquirrel's own MCP client uses the same function.
    Decision Evaluate(std::string_view client, std::string_view line, const MachineState& state);

    // One JSON line in RSCore's activity-log style.
    std::string ToJsonLine(const GuardRecord& record);

    std::string_view VerdictName(Verdict verdict);

    class RSGuard
    {
    public:
        using Clock = std::chrono::system_clock;

        struct Options
        {
            GuardMode            mode             = GuardMode::LogOnly;
            std::chrono::seconds approvalLifetime = std::chrono::seconds(60);
            std::chrono::seconds redAfterRefusal  = std::chrono::seconds(10);
            std::size_t          recentLineCount  = 8;
        };

        explicit RSGuard(Options options);

        void SetSink(std::function<void(const GuardRecord&)> sink);
        void SetClock(std::function<Clock::time_point()> clock); // tests
        void SetMode(GuardMode mode);

        // GUI thread, once per command, before it runs.
        Decision Check(std::string_view client, std::string_view line, const MachineState& state);

        // The text the hook sends back for a command that did not run.
        static std::string ReplyText(const Decision& decision);

        // Approval prompt at the machine (app layer).
        std::vector<PendingApproval> Pending() const;
        bool                         Approve(std::uint64_t id);
        bool                         Reject(std::uint64_t id);

        // Status light for the menu bar.
        LightState Light(bool connected, bool armed) const;

    private:
        struct Approval
        {
            PendingApproval    request;
            bool               approved = false;
            Clock::time_point  until;
        };

        void DropExpired(Clock::time_point now);
        void Record(const Decision& decision, std::string_view client, std::string_view line, Clock::time_point now);

        Options                                 m_options;
        std::function<void(const GuardRecord&)> m_sink;
        std::function<Clock::time_point()>      m_clock;

        mutable std::mutex      m_mutex; // guards everything below
        std::vector<Approval>   m_approvals;
        std::deque<std::string> m_recentLines;
        Clock::time_point       m_lastRefusal{};
        std::uint64_t           m_nextApprovalId = 1;
    };
}

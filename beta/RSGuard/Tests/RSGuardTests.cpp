// RS Guard rules, approvals, log-only mode, records and the light. No APACE needed.

#include "RSGuard/RSGuard.h"

#include <gtest/gtest.h>

using namespace redsquirrel::guard;

namespace
{
    MachineState Real()
    {
        return MachineState{};
    }

    MachineState Simulated()
    {
        MachineState state;
        state.globalSimulation = true;
        return state;
    }

    Verdict RuleFor(std::string_view line, const MachineState& state, std::string_view client = "claude-code")
    {
        return Evaluate(client, line, state).ruleVerdict;
    }

    struct FakeClock
    {
        RSGuard::Clock::time_point now = RSGuard::Clock::time_point(std::chrono::seconds(1'800'000'000));
    };
}

// ---- rules ----

TEST(RSGuardRules, ReadIsAllowedForAnyone)
{
    EXPECT_EQ(RuleFor("list Resource Manager", Real(), ""), Verdict::Allow);
    EXPECT_EQ(RuleFor("axes.list", Real(), ""), Verdict::Allow);
    EXPECT_EQ(RuleFor("graph.problems", Real()), Verdict::Allow);
}

TEST(RSGuardRules, UnnamedCallersOnlyRead)
{
    EXPECT_EQ(RuleFor("visu.show Table", Real(), ""), Verdict::Refuse);
    EXPECT_EQ(RuleFor("click Power", Simulated(), ""), Verdict::Refuse);
    EXPECT_EQ(RuleFor("visu.show Table", Real()), Verdict::Allow);
}

TEST(RSGuardRules, GuiInputAsksOnARealMachine)
{
    EXPECT_EQ(RuleFor("click Power", Simulated()), Verdict::Allow);
    EXPECT_EQ(RuleFor("click Power", Real()), Verdict::Ask);
    EXPECT_EQ(RuleFor("key Ctrl+S", Real()), Verdict::Ask);
}

TEST(RSGuardRules, ProcessEditsWaitForTheRunToEnd)
{
    MachineState running = Simulated();
    running.executionActive = true;
    EXPECT_EQ(RuleFor("nodes.add Delay 100 200", running), Verdict::Refuse);
    EXPECT_EQ(RuleFor("nodes.add Delay 100 200", Simulated()), Verdict::Allow);
    EXPECT_EQ(RuleFor("nodes.delete 5", Real()), Verdict::Ask);
}

TEST(RSGuardRules, MotionNeedsSimulationOrArming)
{
    EXPECT_EQ(RuleFor("process.start Main", Real()), Verdict::Refuse);
    EXPECT_EQ(RuleFor("process.start Main", Simulated()), Verdict::Allow);
    MachineState armed = Real();
    armed.armed = true;
    EXPECT_EQ(RuleFor("multiaxis.move Gantry x=10", armed), Verdict::Allow);
}

TEST(RSGuardRules, AxisCommandsByCommandWord)
{
    EXPECT_EQ(RuleFor("axes.cmd Z Stop", Real(), ""), Verdict::Allow) << "Stop needs no name and no simulation";
    EXPECT_EQ(RuleFor("axes.cmd Z abort", Real()), Verdict::Allow) << "case-insensitive";
    EXPECT_EQ(RuleFor("axes.cmd Z StartAbs 10", Real()), Verdict::Refuse);
    EXPECT_EQ(RuleFor("axes.cmd Z StartAbs 10", Simulated()), Verdict::Allow);
    EXPECT_EQ(RuleFor("axes.cmd Z BrakeRel", Simulated()), Verdict::Ask) << "a brake always asks";
    EXPECT_EQ(RuleFor("axes.cmd Z ClearError", Real()), Verdict::Ask);
    EXPECT_EQ(RuleFor("axes.cmd Z ClearError", Simulated()), Verdict::Allow);
    EXPECT_EQ(RuleFor("axes.cmd Z SetSecret 1", Simulated()), Verdict::Refuse) << "unknown command word";
    EXPECT_EQ(RuleFor("axes.cmd Z", Simulated()), Verdict::Refuse);
}

TEST(RSGuardRules, AxisOwnSimulationCounts)
{
    MachineState mixed = Real();
    mixed.isAxisSimulated = [](std::string_view axis) { return axis == "SimX"; };
    EXPECT_EQ(RuleFor("axes.move SimX 10", mixed), Verdict::Allow);
    EXPECT_EQ(RuleFor("axes.move RealZ 10", mixed), Verdict::Refuse);
    EXPECT_EQ(RuleFor("axes.cmd SimX PwrOn", mixed), Verdict::Allow);
}

TEST(RSGuardRules, ArgumentRules)
{
    EXPECT_EQ(Evaluate("c", "sim.speed", Real()).verbClass, VerbClass::Read);
    EXPECT_EQ(Evaluate("c", "sim.speed 4", Real()).verbClass, VerbClass::View);
    EXPECT_EQ(RuleFor("log.level None", Real()), Verdict::Refuse) << "logging cannot be switched off remotely";
    EXPECT_EQ(RuleFor("log.level Info", Real()), Verdict::Allow);
    EXPECT_EQ(RuleFor("strictclick off", Simulated()), Verdict::Ask);
    EXPECT_EQ(RuleFor("strictclick on", Simulated()), Verdict::Allow);
}

TEST(RSGuardRules, FilePathsStayInsideTheAllowedFolders)
{
    MachineState state = Simulated();
    state.allowedFolders = { "/work/apace/shots" };
    state.workingFolder  = "/work/apace";
    EXPECT_EQ(RuleFor("screenshot path=/work/apace/shots/a.png", state), Verdict::Allow);
    EXPECT_EQ(RuleFor("screenshot shots/b.png", state), Verdict::Allow) << "relative to the working folder";
    EXPECT_EQ(RuleFor("screenshot /etc/a.png", state), Verdict::Refuse);
    EXPECT_EQ(RuleFor("screenshot shots/../../x.png", state), Verdict::Refuse);
    EXPECT_EQ(RuleFor("screenshot path=/work/apace/shots_evil/a.png", state), Verdict::Refuse) << "prefix trick";
    EXPECT_EQ(RuleFor("config.load /work/apace/shots/m.mcpar", state), Verdict::Ask) << "inside, but config asks";
    EXPECT_EQ(RuleFor("process.export C:/Windows/x.xml", state), Verdict::Refuse);
    EXPECT_EQ(RuleFor("screenshot a.png", Simulated()), Verdict::Refuse) << "no folders allowed: no files";
}

TEST(RSGuardRules, UnknownAndSmuggledLinesAreRefused)
{
    EXPECT_EQ(RuleFor("format.disk", Simulated()), Verdict::Refuse);
    EXPECT_EQ(RuleFor("hover x\nclick Power", Simulated()), Verdict::Refuse);
    EXPECT_EQ(RuleFor(std::string_view("ping\0click", 10), Simulated()), Verdict::Refuse);
    EXPECT_EQ(RuleFor("   ", Simulated()), Verdict::Refuse);
}

TEST(RSGuardRules, EveryAxisCommandAndVerbHasAClass)
{
    EXPECT_GE(Verbs().size(), 60u);
    EXPECT_GE(AxisCommands().size(), 19u);
    EXPECT_NE(FindVerb("hello"), nullptr);
    EXPECT_TRUE(FindVerb("hello")->isProposed);
}

// ---- the guard: approvals, modes, records, light ----

TEST(RSGuard, AskThenApproveAllowsOnce)
{
    FakeClock clock;
    RSGuard   guard({ GuardMode::Enforce });
    guard.SetClock([&] { return clock.now; });

    const Decision first = guard.Check("claude-code", "click Power", Real());
    ASSERT_EQ(first.verdict, Verdict::Ask);
    EXPECT_NE(RSGuard::ReplyText(first).find("needs approval at the machine"), std::string::npos);
    ASSERT_EQ(guard.Pending().size(), 1u);

    EXPECT_EQ(guard.Check("claude-code", "click Power", Real()).approvalId, first.approvalId) << "no duplicate prompt";
    ASSERT_TRUE(guard.Approve(first.approvalId));
    EXPECT_EQ(guard.Check("other-client", "click Power", Real()).verdict, Verdict::Ask) << "approval is per caller";
    EXPECT_EQ(guard.Check("claude-code", "click Power", Real()).verdict, Verdict::Allow);
    EXPECT_EQ(guard.Check("claude-code", "click Power", Real()).verdict, Verdict::Ask) << "only once";
}

TEST(RSGuard, ApprovalsExpire)
{
    FakeClock clock;
    RSGuard   guard({ GuardMode::Enforce, std::chrono::seconds(30) });
    guard.SetClock([&] { return clock.now; });

    const Decision asked = guard.Check("c", "config.reload", Real());
    ASSERT_TRUE(guard.Approve(asked.approvalId));
    clock.now += std::chrono::seconds(31);
    EXPECT_EQ(guard.Check("c", "config.reload", Real()).verdict, Verdict::Ask);
    EXPECT_FALSE(guard.Approve(asked.approvalId));
}

TEST(RSGuard, RejectDropsTheRequest)
{
    RSGuard        guard({ GuardMode::Enforce });
    const Decision asked = guard.Check("c", "quit", Real());
    EXPECT_TRUE(guard.Reject(asked.approvalId));
    EXPECT_TRUE(guard.Pending().empty());
}

TEST(RSGuard, LogOnlyAllowsButRecordsTheRule)
{
    std::vector<GuardRecord> records;
    RSGuard                  guard({ GuardMode::LogOnly });
    guard.SetSink([&](const GuardRecord& record) { records.push_back(record); });

    const Decision decision = guard.Check("claude-code", "axes.cmd Z StartAbs 10", Real());
    EXPECT_EQ(decision.verdict, Verdict::Allow);
    EXPECT_EQ(decision.ruleVerdict, Verdict::Refuse);
    EXPECT_TRUE(guard.Pending().empty()) << "log-only asks nobody";
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(records[0].verdict, "allow");
    EXPECT_EQ(records[0].ruleVerdict, "refuse");
    EXPECT_EQ(records[0].mode, "log-only");
}

TEST(RSGuard, RecordIsOneJsonLine)
{
    std::string line;
    RSGuard     guard({ GuardMode::Enforce });
    guard.SetSink([&](const GuardRecord& record) { line = ToJsonLine(record); });
    guard.Check("", "click \"Power \\ On\"", Real());

    EXPECT_EQ(line.find('\n'), std::string::npos);
    EXPECT_NE(line.find("\"kind\":\"rsguard\""), std::string::npos);
    EXPECT_NE(line.find("\"client\":\"(unnamed)\""), std::string::npos);
    EXPECT_NE(line.find("\\\"Power \\\\ On\\\""), std::string::npos) << line;
    EXPECT_NE(line.find("\"table\":\""), std::string::npos);
}

TEST(RSGuard, LightFollowsTheState)
{
    FakeClock clock;
    RSGuard   guard({ GuardMode::Enforce });
    guard.SetClock([&] { return clock.now; });

    EXPECT_EQ(guard.Light(false, false).colour, LightColour::Red);
    EXPECT_EQ(guard.Light(true, false).colour, LightColour::Green);
    EXPECT_EQ(guard.Light(true, true).colour, LightColour::Yellow) << "armed";

    const Decision asked = guard.Check("c", "quit", Real());
    EXPECT_EQ(guard.Light(true, false).colour, LightColour::Yellow) << "waiting for approval";
    guard.Reject(asked.approvalId);

    guard.Check("c", "format.disk", Real());
    EXPECT_EQ(guard.Light(true, false).colour, LightColour::Red);
    clock.now += std::chrono::seconds(11);
    EXPECT_EQ(guard.Light(true, false).colour, LightColour::Green);
    EXPECT_FALSE(guard.Light(true, false).recentLines.empty());
}

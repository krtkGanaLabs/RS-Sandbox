#include "RedSquirrelIntegrationSet.h"

#include <random>

namespace redsquirrel
{
	const char* PlanStepKindName(PlanStepKind kind)
	{
		switch (kind)
		{
		case PlanStepKind::RememberState: return "remember-state";
		case PlanStepKind::SimOn: return "sim-on";
		case PlanStepKind::ResetAll: return "reset-all";
		case PlanStepKind::HomeAxes: return "home-axes";
		case PlanStepKind::RestoreParams: return "restore-params";
		case PlanStepKind::RestoreSimAndSelection: return "restore-sim-and-selection";
		case PlanStepKind::DirtyCheck: break;
		}
		return "dirty-check";
	}

	const std::vector<PlanStepKind>& AllPlanStepKinds()
	{
		static const std::vector<PlanStepKind> kinds = { PlanStepKind::RememberState, PlanStepKind::SimOn, PlanStepKind::ResetAll, PlanStepKind::HomeAxes,
			PlanStepKind::RestoreParams, PlanStepKind::RestoreSimAndSelection, PlanStepKind::DirtyCheck };
		return kinds;
	}

	bool ParsePlanStepKind(const std::string& name, PlanStepKind& kind)
	{
		for (const PlanStepKind each : AllPlanStepKinds())
			if (name == PlanStepKindName(each))
			{
				kind = each;
				return true;
			}
		return false;
	}

	std::string PlanStepTitle(PlanStepKind kind)
	{
		switch (kind)
		{
		case PlanStepKind::RememberState: return "Remember the simulation state, the selected process and the parameters";
		case PlanStepKind::SimOn: return "Switch simulation on";
		case PlanStepKind::ResetAll: return "Reset all processes";
		case PlanStepKind::HomeAxes: return "Home the axes the test needs";
		case PlanStepKind::RestoreParams: return "Put the parameters back";
		case PlanStepKind::RestoreSimAndSelection: return "Put back the simulation state and the selection";
		case PlanStepKind::DirtyCheck: break;
		}
		return "Check that APACE has no unsaved changes";
	}

	std::vector<PlanStep> DefaultSetupPlan()
	{
		return { { PlanStepKind::RememberState, {} }, { PlanStepKind::SimOn, {} }, { PlanStepKind::ResetAll, {} }, { PlanStepKind::HomeAxes, {} } };
	}

	std::vector<PlanStep> DefaultTeardownPlan()
	{
		return { { PlanStepKind::RestoreParams, {} }, { PlanStepKind::RestoreSimAndSelection, {} }, { PlanStepKind::ResetAll, {} }, { PlanStepKind::DirtyCheck, {} } };
	}

	std::vector<RunUnit> BuildRunUnits(const TestSetSpec& set)
	{
		std::vector<RunUnit> units;
		for (std::size_t test = 0; test < set.tests.size(); ++test)
		{
			if (set.tests[test].perRow && !set.table.rows.empty())
				for (std::size_t row = 0; row < set.table.rows.size(); ++row)
					units.push_back({ test, static_cast<int>(row) });
			else
				units.push_back({ test, -1 });
		}
		return units;
	}

	std::vector<RunUnit> ShuffleRunUnits(std::vector<RunUnit> units, unsigned seed)
	{
		std::mt19937 generator(seed);
		for (std::size_t last = units.size(); last > 1; --last)
		{
			const std::size_t chosen = static_cast<std::size_t>(generator() % last);
			std::swap(units[chosen], units[last - 1]);
		}
		return units;
	}
}

#include "GUI_RedSquirrelTestEngine.h"

#include <algorithm>
#include <ctime>
#include <optional>

#include "RedSquirrelIntegrationSimulator.h"
#include "RedSquirrelUiBackground.h"
#ifdef REDSQUIRREL_WITH_APACE_LINK
#include "GUI_RedSquirrelApaceLink.h"
#include "RedSquirrelApaceIntegrationBackend.h"
#include "RedSquirrelApaceLinkClient.h"
#endif

namespace redsquirrel
{
	using Json = nlohmann::json;

	std::string LocalTimeText()
	{
		const std::time_t now = std::time(nullptr);
		std::tm local{};
#ifdef _WIN32
		localtime_s(&local, &now);
#else
		localtime_r(&now, &local);
#endif
		char text[16] = {};
		std::strftime(text, sizeof(text), "%H:%M", &local);
		return text;
	}

	Json PlanStepsToJson(const std::vector<PlanStep>& plan)
	{
		Json steps = Json::array();
		for (const PlanStep& step : plan)
		{
			Json json = { { "step", PlanStepKindName(step.kind) } };
			if (!step.axes.empty())
				json["axes"] = step.axes;
			steps.push_back(json);
		}
		return steps;
	}

	std::vector<PlanStep> PlanStepsFromJson(const Json& json, const std::vector<PlanStep>& fallback)
	{
		if (!json.is_array())
			return fallback;
		std::vector<PlanStep> plan;
		for (const Json& item : json)
		{
			PlanStep step;
			if (!item.is_object() || !item.contains("step") || !item["step"].is_string() || !ParsePlanStepKind(item["step"].get<std::string>(), step.kind))
				continue;
			if (item.contains("axes") && item["axes"].is_array())
				for (const Json& axis : item["axes"])
					if (axis.is_string())
						step.axes.push_back(axis.get<std::string>());
			plan.push_back(step);
		}
		return plan;
	}

	Json ColumnDefsToJson(const std::vector<DataColumn>& columns)
	{
		Json defs = Json::array();
		for (const DataColumn& column : columns)
		{
			Json json = { { "name", column.name }, { "role", ColumnRoleName(column.role) } };
			if (!column.unit.empty())
				json["unit"] = column.unit;
			if (!column.binds.empty())
				json["binds"] = column.binds;
			defs.push_back(json);
		}
		return defs;
	}

	std::vector<DataColumn> ColumnDefsFromJson(const Json& json)
	{
		std::vector<DataColumn> columns;
		if (!json.is_array())
			return columns;
		for (const Json& item : json)
		{
			if (!item.is_object() || !item.contains("name") || !item["name"].is_string())
				continue;
			DataColumn column;
			column.name = item["name"].get<std::string>();
			if (item.contains("role") && item["role"].is_string())
				ParseColumnRole(item["role"].get<std::string>(), column.role);
			column.unit = item.value("unit", std::string());
			column.binds = item.value("binds", std::string());
			columns.push_back(column);
		}
		return columns;
	}

	TestSetSpec EngineSetFromSuiteJson(const Json& suiteJson, const std::set<std::string>& onlyTests, std::vector<std::string>* notes)
	{
		Json document = suiteJson;
		// The editor keeps the table's columns as plain names (the stored schema), and their roles beside them.
		if (document.is_object() && document.contains("dataTable") && document["dataTable"].is_object() && document["dataTable"].contains("columnDefs"))
			document["dataTable"]["columns"] = document["dataTable"]["columnDefs"];
		TestSetSpec set = TestSetFromJson(document, notes);
		if (!onlyTests.empty())
			set.tests.erase(std::remove_if(set.tests.begin(), set.tests.end(), [&onlyTests](const TestCaseSpec& test) { return (onlyTests.count(test.name) == 0); }), set.tests.end());
		return set;
	}

	bool IsNotAvailableDetail(const std::string& detail)
	{
		return (detail.find("is not available yet") != std::string::npos);
	}

	std::string NeedsNewerApaceText(const std::string& detail)
	{
		const std::size_t at = detail.find(" is not available yet");
		if (at == std::string::npos)
			return detail;
		const std::size_t from = detail.rfind(' ', at == 0 ? 0 : at - 1);
		const std::string message = detail.substr(from == std::string::npos ? 0 : from + 1, at - (from == std::string::npos ? 0 : from + 1));
		return ("needs a newer APACE remote control (" + message + ")");
	}

	std::string ResultDetailText(const std::string& detail)
	{
		return (IsNotAvailableDetail(detail) ? NeedsNewerApaceText(detail) : detail);
	}

	std::unique_ptr<IntegrationBackend> MakeDemoSimulator()
	{
		std::unique_ptr<SimulatorBackend> machine = std::make_unique<SimulatorBackend>();
		machine->AddAxis("X");
		machine->AddAxis("Y");
		machine->AddAxis("Z");
		machine->DefineParam("Motion", "Target", "10");
		machine->DefineParam("Motion", "Speed", "100");
		SimulatedStep move;
		move.name = "Move";
		move.axis = "X";
		move.targetParam = "Motion/Target";
		move.hasLimits = true;
		move.minimum = -50.0;
		move.maximum = 400.0;
		move.milliseconds = 120;
		move.data = { { "Move.result", "ok" } };
		SimulatedStep finish;
		finish.name = "Finish";
		finish.milliseconds = 30;
		finish.log = { { "INFO", "finished" } };
		SimulatedProcess moveX;
		moveX.name = "MoveX";
		moveX.steps = { move, finish };
		machine->AddProcess(moveX);
		machine->MarkClean();
		return machine;
	}

	GUI_RedSquirrelTestEngine::GUI_RedSquirrelTestEngine() : state(std::make_shared<State>())
	{
	}

	bool GUI_RedSquirrelTestEngine::Running() const
	{
		return !state->over.load();
	}

	std::shared_ptr<const EngineRunView> GUI_RedSquirrelTestEngine::View() const
	{
		return state->board.Get();
	}

	std::uint64_t GUI_RedSquirrelTestEngine::Version() const
	{
		return state->board.Version();
	}

	bool GUI_RedSquirrelTestEngine::Start(const Json& suiteJson, const std::set<std::string>& onlyTests, EngineTarget target, int apacePort, const std::string& label,
		bool wholeSet, const EnginePlaybooks& playbooks, std::string& problem)
	{
		if (Running())
		{
			problem = "A test set is running";
			return false;
		}
#ifndef REDSQUIRREL_WITH_APACE_LINK
		if (target == EngineTarget::Apace)
		{
			problem = "This build has no APACE link";
			return false;
		}
#endif
		EngineRunView first;
		first.target = target;
		first.label = label;
		first.wholeSet = wholeSet;
		first.set = EngineSetFromSuiteJson(suiteJson, onlyTests, &first.notes);
		if (first.set.tests.empty())
		{
			problem = "There is no test to run";
			return false;
		}
		first.number = ++started;
		const std::shared_ptr<State> fresh = std::make_shared<State>();
		fresh->port = apacePort;
#ifdef REDSQUIRREL_WITH_APACE_LINK
		// The run talks to APACE through the link's own connection, not a second one: APACE may accept only one client.
		fresh->linkClient = &GUI_RedSquirrelApaceLink::Instance().Service().Client();
#endif
		fresh->playbooks = std::make_shared<const EnginePlaybooks>(playbooks);
		fresh->over = false;
		fresh->board.Publish(std::make_shared<const EngineRunView>(first));
		state = fresh;
		Launch(fresh, first, nullptr);
		return true;
	}

	void GUI_RedSquirrelTestEngine::Continue()
	{
		const std::shared_ptr<const EngineRunView> view = state->board.Get();
		if (!view || state->over.load() || !view->run.blocked)
			return;
		Launch(state, *view, &view->run);
	}

	void GUI_RedSquirrelTestEngine::Stop()
	{
		const std::shared_ptr<const EngineRunView> view = state->board.Get();
		if (!view || !view->run.blocked || !state->over.load())
			return;
		EngineRunView ended = *view;
		ended.stopped = true;
		ended.finished = true;
		ended.finishedAt = LocalTimeText();
		state->board.Publish(std::make_shared<const EngineRunView>(ended));
	}

	void GUI_RedSquirrelTestEngine::Cancel()
	{
		state->cancel = true;
		if (state->task.load() != 0)
			TaskHub::Instance().Cancel(state->task.load());
	}

	// Called with the run still marked over when it continues after "left APACE dirty": the flag goes false here, on the UI thread.
	void GUI_RedSquirrelTestEngine::Launch(const std::shared_ptr<State>& run, const EngineRunView& first, const SetRunResult* resume)
	{
		run->over = false;
		run->cancel = false;
		EngineRunView begin = first;
		begin.finished = false;
		if (resume != nullptr)
		{
			begin.run.blocked = false;
			begin.run.blockedBecause.clear();
		}
		run->board.Publish(std::make_shared<const EngineRunView>(begin));
		std::optional<SetRunResult> resumeFrom;
		if (resume != nullptr)
			resumeFrom = *resume;
		SubmitOptions options;
		options.lane = TaskLane::Normal;
		options.key = "integration.run";
		options.logAction = true;   // a run the person started: one action log entry when it ends
		run->task = TaskHub::Instance().Submit("Integration: " + first.label, TaskKind::Checks,
			[run, begin, resumeFrom](TaskContext& context)
			{
				EngineRunView view = begin;
				try
				{
					std::unique_ptr<IntegrationBackend> backend;
#ifdef REDSQUIRREL_WITH_APACE_LINK
					struct LinkRunMark
					{
						bool on = false;
						~LinkRunMark() { if (on) GUI_RedSquirrelApaceLink::IntegrationRunEnded(); }
					} linkRunMark;
#endif
					if (begin.target == EngineTarget::Simulator)
						backend = MakeDemoSimulator();
#ifdef REDSQUIRREL_WITH_APACE_LINK
					else
					{
						// The engine talks to APACE on the link's connection, in this task: its exchanges take turns with the
						// link service's own, one at a time.
						std::unique_ptr<ApaceIntegrationBackend> link = std::make_unique<ApaceIntegrationBackend>(*run->linkClient);
						GUI_RedSquirrelApaceLink::IntegrationRunStarted();   // the run cards say so while it goes
						linkRunMark.on = true;
						for (const BackendFeature feature : AllBackendFeatures())
							if (!link->Capabilities().Has(feature))
								view.messagesMissing.push_back(BackendFeatureMessage(feature));
						backend = std::move(link);
					}
#endif
					view.backendName = backend ? backend->Name() : std::string();
					static const std::atomic<bool> never{ false };
					const std::atomic<bool>* cancelFlag = context.CancelFlag() != nullptr ? context.CancelFlag() : &never;
					RunOptions runOptions;
					runOptions.cancel = cancelFlag;
					runOptions.processTimeoutMilliseconds = 60000;
					// A playbook target runs only when it is Verified in its current version; the page's flow runner is not wired to it yet,
					// so a Verified one is reported by the engine as not run rather than run.
					const std::shared_ptr<const EnginePlaybooks> playbooks = run->playbooks;
					if (playbooks)
					{
						runOptions.verified = &playbooks->verified;
						runOptions.playbookVersion = [playbooks](const std::string& name)
						{
							const auto found = playbooks->versions.find(name);
							return (found == playbooks->versions.end() ? std::string() : found->second);
						};
					}
					// Every test as it ends: published, so the page fills in while the set runs.
					EngineRunView partial = view;
					if (resumeFrom)
						partial.run = *resumeFrom;
					runOptions.onResult = [&partial, &run, &context](const TestRunResult& result)
					{
						partial.run.results.push_back(result);
						partial.run.nextPosition = partial.run.results.size();
						run->board.Publish(std::make_shared<const EngineRunView>(partial));
						context.Progress(static_cast<int>(partial.run.results.size()), static_cast<int>(partial.set.tests.size()), result.testName);
					};
					view.run = RunTestSet(view.set, *backend, runOptions, resumeFrom ? &*resumeFrom : nullptr);
					view.finished = !view.run.blocked;
					view.stopped = view.run.cancelled;
					if (view.finished)
						view.finishedAt = LocalTimeText();
				}
				catch (...)
				{
					view.problem = "The test set stopped on an error";
					view.finished = true;
					context.Fail(view.problem);
				}
				run->board.Publish(std::make_shared<const EngineRunView>(view));
				run->over = true;
				UiBackground::Instance().ToUi([] {});   // wakes the window: the page reads the result on its next frame
			},
			options);
	}
}

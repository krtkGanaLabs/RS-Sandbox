#include "GUI_RedSquirrelApaceLink.h"

#ifdef REDSQUIRREL_WITH_APACE_LINK

#include <algorithm>
#include <filesystem>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>

#include "ApaceIconDefault.h"
#include "ApaceIconError.h"
#include "ApaceIconRun.h"
#include "ApaceIconSimulation.h"
#include "GUI_RedSquirrelIcons.h"
#include "GUI_RedSquirrelPictureFile.h"
#include "GUI_RedSquirrelSquirrel.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelActionLog.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"
#include "imgui_internal.h"   // ClearActiveID

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace redsquirrel
{
	namespace
	{
		std::filesystem::path OwnFolder()
		{
#ifdef _WIN32
			wchar_t buffer[MAX_PATH] = {};
			const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
			return (length > 0 && length < MAX_PATH) ? std::filesystem::path(buffer).parent_path() : std::filesystem::path();
#else
			std::error_code error;
			return std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
#endif
		}

		std::string Variable(const char* name)
		{
#ifdef _MSC_VER
#pragma warning(suppress : 4996)   // getenv: read only
#endif
			const char* value = std::getenv(name);
			return std::string(value != nullptr ? value : "");
		}

		Token StateTone(const std::string& state)
		{
			return (state == "State_Done") ? Token::Success : (state == "State_Error") ? Token::Error : (state == "State_Running") ? Token::Warning : Token::TextMuted;
		}

		void Chip(const RedSquirrelTheme& theme, const std::string& label, Token tone)
		{
			PillStyle style = TintedPill(theme, tone, 0.16f);
			style.hoverLift = 0.0f;
			DrawPill(theme, label.c_str(), style);
			ImGui::SameLine();
		}

		bool SameName(const std::string& left, const std::string& right)
		{
			return (left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(), [](unsigned char one, unsigned char other)
			{
				return (std::tolower(one) == std::tolower(other));
			}));
		}

		std::string ClockText(double secondsSince1970)
		{
			const std::time_t moment = static_cast<std::time_t>(secondsSince1970);
			std::tm parts{};
#ifdef _WIN32
			localtime_s(&parts, &moment);
#else
			localtime_r(&moment, &parts);
#endif
			char text[16] = {};
			std::strftime(text, sizeof(text), "%H:%M:%S", &parts);
			return text;
		}
	}

	namespace
	{
		bool Mentions(const std::string& line, const std::string& name);   // defined with the APACE place, below
	}

	namespace
	{
		// What the status chip says: 0 not connected, 1 simulator, 2 simulation, 3 not in simulation.
		int StatusOf(const ApaceLinkSnapshot& snapshot)
		{
			if (!snapshot.reachable)
				return 0;
			if (snapshot.app.user == "simulator")
				return 1;
			return (snapshot.app.known && snapshot.app.simulation && snapshot.app.resourcesOnHardware == 0) ? 2 : 3;
		}
	}

	GUI_RedSquirrelApaceLink& GUI_RedSquirrelApaceLink::Instance()
	{
		static GUI_RedSquirrelApaceLink instance;
		return instance;
	}

	GUI_RedSquirrelApaceLink::GUI_RedSquirrelApaceLink()
	{
		linkPort = ApacePortFromEnvironment();
		service = std::make_unique<ApaceLinkService>(TaskHub::Instance(), *runner, MakeApaceTcpTransport(linkPort.load()));
		// A change in the task: one empty action on the UI thread, so the next frame is drawn with the new snapshot.
		service->SetOnChanged([token = redraw.Capture()] { UiBackground::Instance().ToUi(token, [] {}); });
		ConfigureInBackground();
	}

	std::string GUI_RedSquirrelApaceLink::TargetText() const
	{
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		std::string workspace;
		{
			const std::lock_guard<std::mutex> lock(targetMutex);
			workspace = targetWorkspace;
		}
		return (std::string(catalog && catalog->simulator ? "SIMULATOR" : "APACE") + ", port " + std::to_string(linkPort.load()) + ", workspace "
			+ (workspace.empty() ? std::string("the program's own folder") : workspace));
	}

	void GUI_RedSquirrelApaceLink::StopFromCard(const std::string& process, bool abort, const ApaceLinkSnapshot& snapshot)
	{
		const std::chrono::steady_clock::time_point started = ActionClock();
		service->RequestCommand("process.pause " + process);
		for (const std::string& axis : snapshot.app.axisNames)
			service->RequestCommand("axes.cmd " + axis + " " + (abort ? std::string(kApaceAbortShown) : std::string("Stop")));
		lastCardStop = abort ? "abort" : "stop";
		ActionRecordAt(ActionKind::Apace, std::string(abort ? "Abort " : "Stop ") + process, "asked", started,
			"from the run card: the process paused, " + std::to_string(snapshot.app.axisNames.size()) + (abort ? " axes aborted" : " axes stopped"));
	}

	void GUI_RedSquirrelApaceLink::StopService()
	{
		redraw.Bump();
		service->Shutdown();
		service->WaitUntilIdle(std::chrono::seconds(5));
	}

	void GUI_RedSquirrelApaceLink::Shutdown()
	{
		// The app ends without destroying its statics, so the runner's destructor never runs: the program it started is
		// ended here, as closing RedSquirrel always ended it. Otherwise it would stay behind, holding its port. The stop
		// is asked first (main also asks at the very start of closing) and waited for before anything else.
		runner->Stop();
		runner->WaitUntilDone(std::chrono::seconds(3));
		StopService();
	}

	void GUI_RedSquirrelApaceLink::UsePort(int port)
	{
		StopService();   // only the connection changes; a running program is left alone
		redraw = UiTokenSource();
		service = std::make_unique<ApaceLinkService>(TaskHub::Instance(), *runner, MakeApaceTcpTransport(port));
		service->SetOnChanged([token = redraw.Capture()] { UiBackground::Instance().ToUi(token, [] {}); });
		linkPort = port;
		ConfigureInBackground();
	}

	void GUI_RedSquirrelApaceLink::ConfigureInBackground()
	{
		// The service needs the port, the workspace and where the process lists are kept before the first question is
		// asked, so the kept list of this workspace and port can be offered. The settings are a file: read off the UI thread.
		ApaceLinkService::Options options;
		options.port = linkPort.load();
		UiBackground::Instance().Post([this, options]() mutable
		{
			options.workspace = RedSquirrelCapabilities::Setting("apace_workspace");
			{
				const std::lock_guard<std::mutex> lock(targetMutex);
				targetWorkspace = options.workspace;
			}
			options.catalogFile = UserDataFolder() / "apace-processes.json";
			service->Configure(options);
		});
	}

	std::string GUI_RedSquirrelApaceLink::CatalogLabel(const ApaceProcessCatalog& catalog) const
	{
		if (!catalog.Known())
			return "no process list yet";
		const std::time_t moment = static_cast<std::time_t>(catalog.fetchedAt);
		std::tm parts{};
#ifdef _WIN32
		localtime_s(&parts, &moment);
#else
		localtime_r(&moment, &parts);
#endif
		char when[32] = {};
		std::strftime(when, sizeof(when), "%d.%m. %H:%M", &parts);
		const std::string count = std::to_string(catalog.names.size()) + (catalog.names.size() == 1 ? " process" : " processes");
		return (count + (catalog.simulator ? ", simulator" : "") + (catalog.fromCache ? std::string(", from last connect, ") + when : std::string(", fetched ") + when));
	}

	namespace
	{
		// "run <name>", "start the process <name>", "simulate <name>": where the name starts, or npos when the text is not
		// such a phrase. Case is ignored for the words, never for the name.
		std::size_t RunPhraseNameStart(const std::string& text)
		{
			std::string lower = text;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			std::size_t at = std::string::npos;
			for (const char* verb : { "run ", "start ", "simulate " })
				if (lower.rfind(verb, 0) == 0)
					at = std::string(verb).size();
			if (at == std::string::npos)
				return at;
			for (const char* filler : { "the process ", "process " })
				if (lower.compare(at, std::string(filler).size(), filler) == 0)
				{
					at += std::string(filler).size();
					break;
				}
			return at;
		}
	}

	bool GUI_RedSquirrelApaceLink::DrawRunSuggestions(const RedSquirrelTheme& theme, char* input, std::size_t size, bool inputActive, bool submitted)
	{
		const std::string text = input;
		const std::size_t nameStart = RunPhraseNameStart(text);
		if (nameStart == std::string::npos || text.find('\n') != std::string::npos || (!inputActive && !suggestHovered && !submitted))
		{
			suggestHovered = false;
			suggestShown = 0;
			return false;
		}
		service->Show();   // loads the kept list, and fetches the names when APACE answers
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		const std::string typed = text.substr(nameStart);
		const std::vector<std::string> matches = SuggestApaceProcesses(typed, catalog->names, 8);
		if (submitted)
		{
			// Enter: a part of a name becomes the first match, with its exact spelling; a full name is left as typed.
			if (!typed.empty() && !matches.empty() && !catalog->Has(typed))
				std::snprintf(input, size, "%s%s", text.substr(0, nameStart).c_str(), matches.front().c_str());
			suggestHovered = false;
			suggestShown = 0;
			return false;
		}
		suggestShown = static_cast<int>(matches.size());
		if (matches.empty())
		{
			suggestHovered = false;
			return false;
		}
		bool picked = false;
		const ImVec2 inputTop = ImGui::GetItemRectMin();
		ImGui::SetNextWindowPos(ImVec2(inputTop.x, inputTop.y - theme.metrics.Scaled(8.0f)), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(420.0f), 0.0f));
		if (ImGui::Begin("##apaceSuggestions", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
			| ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNav))
		{
			if (drawingPlaceFrame == ImGui::GetFrameCount())
				ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());   // over the APACE place, which keeps itself in front
			ImGui::TextDisabled("APACE: %s", CatalogLabel(*catalog).c_str());
			for (const std::string& name : matches)
				if (MotionSelectable((name + "##apaceSuggest").c_str()))
				{
					std::snprintf(input, size, "%s%s", text.substr(0, nameStart).c_str(), name.c_str());
					picked = true;
				}
			suggestHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
		}
		ImGui::End();
		if (picked)
		{
			ImGui::ClearActiveID();   // the input lets go of its own copy of the text
			suggestHovered = false;
			suggestShown = 0;
		}
		return picked;
	}

	void GUI_RedSquirrelApaceLink::DrawProcessProperty(const RedSquirrelTheme& theme, std::string& value)
	{
		service->Show();
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		lastProcessProperty = value;
		ImGui::TextUnformatted("Process");
		// The dropdown: a button that opens the list of names (a plain list, so a click script can use it too).
		if (MotionButton(((value.empty() ? std::string("pick a process") : value) + "  " ICON_FA_CARET_DOWN "##apaceProcessCombo").c_str()))
			ImGui::OpenPopup("##apaceProcessList");
		if (ImGui::BeginPopup("##apaceProcessList"))
		{
			if (catalog->names.empty())
				ImGui::TextDisabled("%s", CatalogLabel(*catalog).c_str());
			for (const std::string& name : catalog->names)
				if (MotionSelectable((name + "##apaceProcessPick").c_str(), name == value))
				{
					value = name;
					ImGui::CloseCurrentPopup();
				}
			ImGui::EndPopup();
		}
		// Free text stays possible: a process APACE does not list yet, or one of another workspace.
		char typed[256] = {};
		std::snprintf(typed, sizeof(typed), "%s", value.c_str());
		ImGui::SameLine();
		ImGui::SetNextItemWidth(theme.metrics.Scaled(180.0f));
		if (ImGui::InputTextWithHint("##apaceProcessText", "or type a name", typed, sizeof(typed)))
			value = typed;
		// One reserved line: the warning, or where the names come from.
		if (catalog->Known() && !value.empty() && !catalog->Has(value))
			Chip(theme, "not in APACE's list##apaceProcessUnknown", Token::Warning);
		else
			ImGui::TextDisabled("%s", CatalogLabel(*catalog).c_str());
		ImGui::NewLine();
	}

	void GUI_RedSquirrelApaceLink::Ask(std::function<void(ApaceLinkService&)> request)
	{
		ApaceLinkService::Options options;
		options.port = linkPort.load();
		UiBackground::Instance().Post([this, options, request = std::move(request), chosenNow = chosen, guard = chosenMutex, token = redraw.Capture()]() mutable
		{
			// The settings are a file: read here, not on the UI thread.
			const int savedPort = std::atoi(RedSquirrelCapabilities::Setting("apace_port").c_str());
			if (savedPort >= 1 && savedPort <= 65535 && savedPort != linkPort.load())
			{
				// Settings > APACE link port differs from the port in use: switch on the UI thread, then ask again.
				UiBackground::Instance().ToUi(token, [this, savedPort, again = std::move(request)]() mutable
				{
					UsePort(savedPort);
					Ask(std::move(again));
				});
				return;
			}
			options.workspace = RedSquirrelCapabilities::Setting("apace_workspace");
			{
				const std::lock_guard<std::mutex> lock(targetMutex);
				targetWorkspace = options.workspace;
			}
			const std::string settingsProgram = RedSquirrelCapabilities::Setting("apace_program");
			const ApaceRunner::ProgramChoice choice = ApaceRunner::FindProgram(settingsProgram, Variable("APACE_DIR"), OwnFolder());   // reads the disk
			{
				std::scoped_lock lock(*guard);
				*chosenNow = choice;
			}
			options.program = choice.program;
			options.catalogFile = UserDataFolder() / "apace-processes.json";
			service->Configure(options);
			request(*service);
		});
	}

	void GUI_RedSquirrelApaceLink::MarkRunCard(std::size_t index)
	{
		runCard = index;
		hasRunCard = true;
		liveCard = index;
		hasLiveCard = true;
		CardState& card = cards[index];
		card.awaitingEnd = true;
		card.finished = false;
		card.hasReport = false;   // the report of an earlier run of this card is not this run's
		card.reportBefore = service->RunReport();
		card.queued = false;
		card.stopped = false;
		card.startedAt = ImGui::GetTime();
		card.endedAt = 0.0;
		card.overSince = 0.0;
		card.showReport = false;
		card.reportLog.clear();
		card.note.clear();
	}

	const char* GUI_RedSquirrelApaceLink::CardPhaseName(CardPhase phase)
	{
		static const char* const kNames[] = { "Ready", "Queued", "Checking", "Running", "Paused", "Done", "Failed", "Stopped" };
		return kNames[static_cast<int>(phase)];
	}

	void GUI_RedSquirrelApaceLink::StartCard(std::size_t index, const std::string& process)
	{
		if (!service->Snapshot()->reachable)
			OpenConnect(ConnectPhase::Connecting);   // pressing Run was the question: show APACE being reached
		MarkRunCard(index);
		service->Watch(process);
		Ask([process](ApaceLinkService& link) { link.RequestRun(process); });
	}

	// Run on a card. While another card's run is not over this one waits its turn, and says for what; it is never a
	// button that silently does nothing.
	void GUI_RedSquirrelApaceLink::StartOrQueue(std::size_t index, const std::string& process)
	{
		CardState& card = cards[index];
		card.note.clear();
		for (const auto& [otherIndex, other] : cards)
			if (otherIndex != index && other.awaitingEnd)
			{
				card.queued = true;
				card.queuedBehind = other.wanted;
				if (std::find(runQueue.begin(), runQueue.end(), index) == runQueue.end())
					runQueue.push_back(index);
				return;
			}
		// A process that no card here started runs in APACE: starting another would be refused there, so say it.
		for (const std::string& name : service->Snapshot()->app.running)
			if (!SameName(name, process))
			{
				card.note = "APACE is busy with " + name + ": wait for it, or stop it in APACE";
				return;
			}
		if (card.stopped)
			service->RequestCommand("process.reset " + process);   // Stop left it paused in APACE: Run again starts from a clean process
		StartCard(index, process);
	}

	void GUI_RedSquirrelApaceLink::EndRunAsStopped(CardState& card)
	{
		card.stopped = true;
		card.awaitingEnd = false;
		card.finished = true;
		card.confirmAbort = false;
		card.endedAt = ImGui::GetTime();
		// The person stopped the run: what waited behind it is not started by itself.
		for (const std::size_t waiting : runQueue)
		{
			cards[waiting].queued = false;
			cards[waiting].note = "Not started: " + card.wanted + " was stopped";
		}
		runQueue.clear();
	}

	// The run of a card is over: its states are frozen as they ended. If APACE still holds the execution (it blocks
	// closing APACE and editing graphs), the link resets it, as it started it.
	void GUI_RedSquirrelApaceLink::FinishCard(CardState& card, const std::string& process, const ApaceLinkSnapshot& snapshot, bool failed)
	{
		card.awaitingEnd = false;
		card.finished = true;
		card.endedAt = ImGui::GetTime();
		if (failed)
		{
			const std::size_t kept = (std::min)(snapshot.apaceLog.size(), static_cast<std::size_t>(20));
			card.reportLog.assign(snapshot.apaceLog.end() - static_cast<std::ptrdiff_t>(kept), snapshot.apaceLog.end());
		}
		if (std::find(snapshot.stillActive.begin(), snapshot.stillActive.end(), process) != snapshot.stillActive.end())
		{
			service->RequestCommand("process.reset " + process);
			lastAutoReset = process;
		}
	}

	void GUI_RedSquirrelApaceLink::UpdateCards()
	{
		const int frame = ImGui::GetFrameCount();
		if (frame == cardsUpdatedFrame)
			return;
		cardsUpdatedFrame = frame;
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		const double now = ImGui::GetTime();
		bool anyRuns = false;
		for (auto& [index, card] : cards)
		{
			if (!card.awaitingEnd)
				continue;
			if (card.drawnFrame < frame - 1)
			{
				// Not on screen: its run still has to end, or everything queued behind it would wait for ever.
				service->Show();
				const std::shared_ptr<const ApaceRunReport> shared = service->RunReport();
				if (hasRunCard && runCard == index && shared != card.reportBefore && !shared->asked.empty() && SameName(shared->asked, card.wanted))
				{
					card.report = *shared;
					card.hasReport = true;
				}
				const std::string process = (card.hasReport && !card.report.process.empty()) ? card.report.process : card.wanted;
				if (card.hasReport && !card.report.started && !card.report.failure.empty())
				{
					card.awaitingEnd = false;
					card.endedAt = now;
				}
				else if (card.hasReport && card.report.started)
					for (const ApaceProcessRow& row : snapshot->processes)
						if (row.name == process && ApaceStateIsOver(row.state))
						{
							if (card.overSince <= 0.0)
								card.overSince = now;
							else if (now - card.overSince > 0.5)
							{
								card.nodes.state = row.state;
								FinishCard(card, process, *snapshot, row.state == "State_Error");
							}
						}
			}
			anyRuns = anyRuns || card.awaitingEnd;
		}
		if (anyRuns || runQueue.empty())
			return;
		const std::size_t next = runQueue.front();
		runQueue.pop_front();
		CardState& card = cards[next];
		card.queued = false;
		if (card.wanted.empty())
			return;
		// What the run before left active (a process that ended in an error) would make APACE refuse the next start.
		if (snapshot->app.executionActive && snapshot->app.running.empty())
			service->RequestCommand("process.resetall");
		StartCard(next, card.wanted);
	}

	void GUI_RedSquirrelApaceLink::RunProcess(const std::string& process)
	{
		for (auto card = cards.rbegin(); card != cards.rend(); ++card)
			if (SameName(card->second.wanted, process))
			{
				StartOrQueue(card->first, process);   // the card's own Run: it may have to wait for another card's run
				return;
			}
		service->Watch(process);
		Ask([process](ApaceLinkService& link) { link.RequestRun(process); });
	}

	Json GUI_RedSquirrelApaceLink::StateJson() const
	{
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		const std::shared_ptr<const ApaceRunReport> report = service->RunReport();
		std::string nodeError;
		for (const ApaceNodeRow& node : snapshot->watched.nodes)
			if (!node.error.empty())
				nodeError = node.error;
		Json state = { { "apace_link_ready", snapshot->reachable ? "yes" : "no" }, { "apace_link_simulation", snapshot->app.simulation ? "on" : "off" },
			{ "apace_link_on_hardware", std::to_string(snapshot->app.resourcesOnHardware) },
			{ "apace_link_run", report->started ? "started" : report->failure.empty() ? "none" : "failed" }, { "apace_link_node_error", nodeError.empty() ? "none" : "yes" },
			{ "apace_link_last_result", snapshot->log.empty() ? std::string("none") : ApaceCommandOutcomeName(snapshot->log.back().outcome) },
			{ "apace_link_connect", connectPhase == ConnectPhase::Hidden ? "hidden" : connectPhase == ConnectPhase::Ask ? "ask" : connectPhase == ConnectPhase::Connecting ? "connecting"
				: connectPhase == ConnectPhase::Connected ? "connected" : "failed" } };
		for (const ApaceProcessRow& row : snapshot->processes)
			state["apace_process_" + row.name] = ApaceStateLabel(row.state);   // apace_process_DemoRun=Done
		// The run cards of the chat: how many, and what the first one shows (its rows must not change while a later card runs).
		std::string stillActive;
		for (const std::string& name : snapshot->stillActive)
			stillActive += (stillActive.empty() ? "" : ",") + name;
		state["apace_link_stalled"] = snapshot->stalled ? "yes" : "no";
		state["apace_link_still_active"] = stillActive.empty() ? std::string("none") : stillActive;
		state["apace_link_auto_reset"] = lastAutoReset.empty() ? std::string("none") : lastAutoReset;
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		state["apace_catalog"] = !catalog->Known() ? std::string("none") : catalog->fromCache ? "kept" : catalog->simulator ? "simulator" : "live";
		state["apace_catalog_count"] = std::to_string(catalog->names.size());
		state["apace_suggestions"] = std::to_string(suggestShown);
		state["apace_did_you_mean"] = lastDidYouMean.empty() ? std::string("none") : lastDidYouMean;
		state["apace_card_last_stop"] = lastCardStop.empty() ? std::string("none") : lastCardStop;
		state["apace_link_revealed"] = lastRevealedStep.empty() ? std::string("none") : lastRevealedStep;
		state["apace_property_process"] = lastProcessProperty.empty() ? std::string("none") : lastProcessProperty;
		static const char* const kStatusNames[] = { "not_connected", "simulator", "simulation", "not_in_simulation" };
		state["apace_status_chip"] = kStatusNames[StatusOf(*snapshot)];
		// Each card's one state by its process (the newest card of a process wins), and what waits.
		for (const auto& [index, card] : cards)
			if (!card.wanted.empty())
				state["apace_card_phase_" + card.wanted] = CardPhaseName(static_cast<CardPhase>(card.phase));
		state["apace_queue"] = std::to_string(runQueue.size());
		state["apace_integration_run"] = IntegrationRunGoes() ? "yes" : "no";
		// The APACE place and a clean close.
		const std::shared_ptr<const ApaceCloseState> close = service->CloseState();
		state["apace_close"] = ApaceClosePhaseName(close->phase);
		std::string unsaved;
		for (const std::string& module : close->modules)
			unsaved += (unsaved.empty() ? "" : ",") + module;
		state["apace_close_modules"] = unsaved.empty() ? std::string("none") : unsaved;
		state["apace_place_cards"] = std::to_string(placeCards.size());
		state["apace_place_axes"] = std::to_string(snapshot->axes.size());
		state["apace_place_log"] = snapshot->logSupported ? std::to_string(snapshot->apaceLog.size()) : std::string("unsupported");
		state["apace_place_machine"] = snapshot->info.known ? snapshot->info.machine : snapshot->infoSupported ? std::string("none") : std::string("unsupported");
		std::string checks;
		for (const auto& [name, problems] : snapshot->checks)
			if (!problems.empty())
				checks += (checks.empty() ? "" : ",") + name + "=" + std::to_string(problems.size());
		state["apace_place_checks"] = !snapshot->checkSupported ? std::string("unsupported") : snapshot->checks.empty() ? std::string("none") : checks.empty() ? std::string("fine") : checks;
		// Without process.check: per process, how many lines of graph.problems name it.
		std::string graph;
		for (const ApaceProcessRow& row : snapshot->processes)
		{
			const auto named = std::count_if(snapshot->graphLines.begin(), snapshot->graphLines.end(), [&row](const std::string& line) { return Mentions(line, row.name); });
			if (named > 0)
				graph += (graph.empty() ? "" : ",") + row.name + "=" + std::to_string(named);
		}
		state["apace_place_graph"] = !snapshot->graphLinesKnown ? std::string("none") : graph.empty() ? std::string("fine") : graph;
		state["apace_place_groups"] = std::any_of(snapshot->processes.begin(), snapshot->processes.end(), [](const ApaceProcessRow& row) { return (!row.group.empty()); }) ? "yes" : "no";
		state["apace_place_login_notice"] = (snapshot->reachable && snapshot->app.known && !snapshot->app.loggedIn) ? "yes" : "no";
		std::string unsavedAtStart;
		for (const std::string& module : service->UnsavedAtStart())
			unsavedAtStart += (unsavedAtStart.empty() ? "" : ",") + module;
		state["apace_unsaved_at_start"] = unsavedAtStart.empty() ? std::string("none") : unsavedAtStart;
		state["apace_place_icon"] = std::to_string(PlaceIconState(*snapshot));
		state["apace_place_note"] = placeNote.empty() ? std::string("none") : placeNote;
		// The chat's cards only; the APACE place's own cards are counted by apace_place_cards.
		state["apace_card_count"] = std::to_string(std::count_if(cards.begin(), cards.end(), [](const auto& card) { return (card.first < kPlaceCardBase); }));
		std::string firstNodes;
		if (!cards.empty())
			for (const ApaceNodeRow& node : cards.begin()->second.nodes.nodes)
				firstNodes += (firstNodes.empty() ? "" : ",") + ApaceStateLabel(node.state);
		state["apace_card_first_nodes"] = firstNodes.empty() ? std::string("none") : firstNodes;
		state["apace_card_first_live"] = (!cards.empty() && hasLiveCard && liveCard == cards.begin()->first) ? "yes" : "no";
		return state;
	}

	bool GUI_RedSquirrelApaceLink::DrawProcessList(const RedSquirrelTheme& theme, const std::vector<ApaceProcessRow>& processes, std::string& selected, float height)
	{
		bool picked = false;
		if (ImGui::BeginChild("##apaceProcesses", ImVec2(0.0f, height), ImGuiChildFlags_Borders))
		{
			if (processes.empty())
				ImGui::TextDisabled("No process listed.");
			if (!processes.empty() && ImGui::BeginTable("##apaceProcessTable", 2, ImGuiTableFlags_RowBg))
			{
				ImGui::TableSetupColumn("Process", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(110.0f));
				for (const ApaceProcessRow& row : processes)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					if (MotionSelectable((row.name + "##apaceProcess").c_str(), selected == row.name, ImGuiSelectableFlags_SpanAllColumns))
					{
						selected = row.name;
						picked = true;
					}
					ImGui::TableNextColumn();
					const std::string label = ApaceStateLabel(row.state) + (row.active && row.paused ? " (paused)" : "");
					ImGui::TextColored(ToVec4(theme.Get(StateTone(row.state))), "%s", label.c_str());
				}
				ImGui::EndTable();
			}
		}
		ImGui::EndChild();
		return picked;
	}

	void GUI_RedSquirrelApaceLink::DrawNodeList(const RedSquirrelTheme& theme, const ApaceProcessDetail& detail, float height)
	{
		if (ImGui::BeginChild("##apaceNodes", ImVec2(0.0f, height), ImGuiChildFlags_Borders))
		{
			if (!detail.known)
				ImGui::TextDisabled("No node states yet.");
			if (detail.known && ImGui::BeginTable("##apaceNodeTable", 3, ImGuiTableFlags_RowBg))
			{
				ImGui::TableSetupColumn("Node", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(120.0f));
				ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(90.0f));
				for (const ApaceNodeRow& node : detail.nodes)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(node.name.c_str());
					if (!node.error.empty())
						TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", node.error.c_str());
					ImGui::TableNextColumn();
					ImGui::TextDisabled("%s", node.type.c_str());
					ImGui::TableNextColumn();
					ImGui::TextColored(ToVec4(theme.Get(StateTone(node.state))), "%s", ApaceStateLabel(node.state).c_str());
				}
				ImGui::EndTable();
			}
		}
		ImGui::EndChild();
	}

	// The run report of a finished card, in the place of its node list: how it ended, how long it took, and for a
	// run that failed the last lines of APACE's log.
	void GUI_RedSquirrelApaceLink::DrawCardReport(const RedSquirrelTheme& theme, const CardState& card, const std::string& process, float height) const
	{
		ImGui::BeginChild("##apaceCardReportBody", ImVec2(0.0f, height), ImGuiChildFlags_Borders);
		std::size_t done = 0;
		const ApaceNodeRow* failedNode = nullptr;
		for (const ApaceNodeRow& node : card.nodes.nodes)
		{
			done += (node.state == "State_Done") ? 1 : 0;
			if (node.state == "State_Error")
				failedNode = &node;
		}
		const char* result = card.stopped ? "stopped" : card.nodes.state == "State_Error" ? "failed" : "done";
		ImGui::Text("%s: %s after %.1f s, %d of %d steps", process.c_str(), result, card.endedAt - card.startedAt, static_cast<int>(done),
			static_cast<int>(card.nodes.nodes.size()));
		if (failedNode != nullptr)
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s (%s): %s", failedNode->name.c_str(), failedNode->type.c_str(),
				failedNode->error.empty() ? "no error text" : failedNode->error.c_str());
		if (failedNode != nullptr && card.reportLog.empty())
			ImGui::TextDisabled("The lines of APACE's log need a newer APACE remote control.");
		for (const ApaceLogLine& line : card.reportLog)
		{
			const Token tone = line.level == "ERROR" ? Token::Error : line.level == "WARN" ? Token::Warning : Token::TextMuted;
			ImGui::TextColored(ToVec4(theme.Get(tone)), "%s %s", ApaceLogClock(line.time).c_str(), line.level.c_str());
			ImGui::SameLine();
			ImGui::TextUnformatted(line.text.c_str());
		}
		ImGui::EndChild();
	}

	bool GUI_RedSquirrelApaceLink::DrawStatusChip(const RedSquirrelTheme& theme)
	{
		UpdateCards();   // the chip is drawn every frame: queued runs go on while no card is on screen
		// A glance every few seconds keeps the chip right while no card or page keeps the state polled.
		const double now = ImGui::GetTime();
		if (now - lastGlance > 5.0)
		{
			lastGlance = now;
			service->RequestPoll();
		}
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		const int status = StatusOf(*snapshot);
		static const char* const kLabels[] = { "not connected##apaceStatusChip", "SIMULATOR##apaceStatusChip", "APACE \xC2\xB7 simulation##apaceStatusChip",
			"APACE \xC2\xB7 not in simulation##apaceStatusChip" };
		static const Token kTones[] = { Token::TextMuted, Token::Warning, Token::Success, Token::Warning };
		PillStyle style = TintedPill(theme, kTones[status], 0.16f);
		const bool clicked = DrawPill(theme, kLabels[status], style);
		if (status == 1)
		{
			// Striped: the stand-in must never be taken for APACE.
			const ImVec2 from = ImGui::GetItemRectMin();
			const ImVec2 to = ImGui::GetItemRectMax();
			ImVec4 stripe = ToVec4(theme.Get(Token::Warning));
			stripe.w = 0.28f;
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			drawList->PushClipRect(from, to, true);
			const float height = to.y - from.y;
			for (float x = from.x - height; x < to.x; x += theme.metrics.Scaled(9.0f))
				drawList->AddLine(ImVec2(x, to.y), ImVec2(x + height, from.y), ImGui::GetColorU32(stripe), theme.metrics.Scaled(2.0f));
			drawList->PopClipRect();
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", status == 0 ? "APACE does not answer on this PC. Click for the APACE section." : status == 1 ? "The stand-in answers, not APACE."
				: status == 2 ? "APACE is in global simulation with nothing on hardware: runs are allowed." : "APACE is not fully in simulation: runs are refused.");
		if (clicked && openSection)
			openSection();
		return clicked;
	}

	void GUI_RedSquirrelApaceLink::DrawStateChips(const RedSquirrelTheme& theme, const ApaceLinkSnapshot& snapshot) const
	{
		const ApaceAppState& app = snapshot.app;
		const_cast<GUI_RedSquirrelApaceLink*>(this)->DrawStatusChip(theme);
		ImGui::SameLine();
		if (snapshot.reachable && app.known)
		{
			if (app.resourcesOnHardware > 0)
				Chip(theme, std::to_string(app.resourcesOnHardware) + " on hardware##apaceChipSim", Token::Warning);
			Chip(theme, "licence " + (app.licence.empty() ? std::string("unknown") : app.licence) + "##apaceChipLicence", app.licenceValid ? Token::Success : Token::Error);
			Chip(theme, (app.loggedIn ? "logged in" : "no login") + std::string("##apaceChipLogin"), app.loggedIn ? Token::Success : Token::Warning);
		}
		else if (snapshot.reachable)
		{
			Chip(theme, std::string(kApaceUnsupportedText) + "##apaceChipOld", Token::Warning);
		}
		ImGui::NewLine();
	}

	void GUI_RedSquirrelApaceLink::DrawRunCard(const RedSquirrelTheme& theme, const std::string& asked, std::size_t index)
	{
		UpdateCards();
		CardState& card = cards[index];
		card.drawnFrame = ImGui::GetFrameCount();
		if (card.awaitingEnd)
			service->ShowPage();   // while its run goes APACE's log is read too, for the run report
		else
			service->Show();
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		std::string& picked = card.picked;
		const std::string wanted = picked.empty() ? asked : picked;
		card.wanted = wanted;
		if (!card.seen)
		{
			// A card that appears becomes the live one; every other card keeps what it last showed.
			card.seen = true;
			liveCard = index;
			hasLiveCard = true;
			if (!wanted.empty())
				service->Watch(wanted);
		}
		const bool live = hasLiveCard && liveCard == index;
		// The chain's report belongs to the card whose Run asked for it; that card keeps its own copy.
		const std::shared_ptr<const ApaceRunReport> shared = service->RunReport();
		if (hasRunCard && runCard == index && shared != card.reportBefore && !shared->asked.empty() && SameName(shared->asked, wanted))
		{
			card.report = *shared;
			card.hasReport = true;
		}
		const ApaceRunReport* report = &card.report;
		const bool mine = card.hasReport;
		const std::string process = (mine && !report->process.empty()) ? report->process : wanted;
		// New node states only for the live card, and only a complete snapshot of its own process: the rows stay
		// until then, they are never cleared first.
		if (live && !card.finished && snapshot->watched.known && SameName(snapshot->watched.name, process))
			card.nodes = snapshot->watched;
		// This card's own run: when its process is over and the card shows that end, the states are frozen. If APACE
		// still holds the execution (it blocks closing APACE and editing graphs), the link resets it, as it started it.
		if (card.awaitingEnd && mine && !report->started && !report->failure.empty())
		{
			card.awaitingEnd = false;   // the chain stopped before the start
			card.endedAt = ImGui::GetTime();
		}
		if (card.awaitingEnd && mine && report->started)
			for (const ApaceProcessRow& row : snapshot->processes)
				if (row.name == process && ApaceStateIsOver(row.state) && (card.nodes.state == row.state || !live))
				{
					if (!live)
						card.nodes.state = row.state;   // another card is the live one: this one ends with the rows it has
					FinishCard(card, process, *snapshot, row.state == "State_Error");
					break;
				}

		// One state per card, with its label and the buttons that belong to it.
		const ApaceProcessRow* ownRow = nullptr;
		for (const ApaceProcessRow& listed : snapshot->processes)
			if (listed.name == process)
				ownRow = &listed;
		const bool chainRuns = card.awaitingEnd && !(mine && (report->started || !report->failure.empty()));
		const bool pausedNow = ownRow != nullptr && (ownRow->state == "State_Paused" || (ownRow->active && ownRow->paused && ownRow->state != "State_Running"));
		CardPhase phase = CardPhase::Ready;
		if (card.queued) phase = CardPhase::Queued;
		else if (chainRuns) phase = CardPhase::Checking;
		else if (card.awaitingEnd) phase = pausedNow ? CardPhase::Paused : CardPhase::Running;
		else if (card.stopped) phase = CardPhase::Stopped;
		else if (card.finished) phase = (card.nodes.state == "State_Error") ? CardPhase::Failed : CardPhase::Done;
		else if (mine && !report->failure.empty()) phase = CardPhase::Failed;
		card.phase = static_cast<int>(phase);

		ImGui::PushID(static_cast<int>(index));
		BeginCard(theme);
		ImGui::Text(ICON_FA_PLAY "  Run %s in APACE", process.empty() ? "a process" : process.c_str());
		if (!drawingPlace && openPlace)
		{
			// The same card on the APACE place, with the processes, the axes and APACE's log around it.
			ImGui::SameLine();
			if (ChipButton(theme, "Open in APACE##apaceCardOpenPlace"))
			{
				if (std::none_of(placeCards.begin(), placeCards.end(), [index](const auto& shown) { return (shown.first == index); }))
					placeCards.emplace_back(index, asked);
				openPlace();
			}
		}
		DrawStateChips(theme, *snapshot);

		// The five steps, always five rows.
		static const char* const kSteps[] = { "APACE is running", "Find the process", "Check APACE's state", "Simulation is on", "Start the process" };
		for (std::size_t step = 0; step < 5; ++step)
		{
			const ApaceRunStep::State state = (mine && step < report->steps.size()) ? report->steps[step].state : ApaceRunStep::State::Pending;
			const char* icon = (state == ApaceRunStep::State::Done) ? ICON_FA_CHECK : (state == ApaceRunStep::State::Failed) ? ICON_FA_XMARK : ICON_FA_MINUS;
			const Token tone = (state == ApaceRunStep::State::Done) ? Token::Success : (state == ApaceRunStep::State::Failed) ? Token::Error : Token::TextMuted;
			ImGui::TextColored(ToVec4(theme.Get(tone)), "%s  %s", icon, kSteps[step]);
			if (mine && step < report->steps.size() && !report->steps[step].detail.empty())
			{
				ImGui::SameLine();
				ImGui::TextDisabled("%s", report->steps[step].detail.c_str());
			}
		}

		// One line for where the run is: the state, the node it is at, how many are done, and the time since Run.
		{
			static const Token kTones[] = { Token::TextMuted, Token::Info, Token::Info, Token::Warning, Token::Warning, Token::Success, Token::Error, Token::Warning };
			Chip(theme, std::string(CardPhaseName(phase)) + "##apaceCardPhase", kTones[static_cast<int>(phase)]);
			const std::size_t total = card.nodes.nodes.size();
			std::size_t done = 0;
			std::string current;
			for (const ApaceNodeRow& node : card.nodes.nodes)
			{
				done += (node.state == "State_Done") ? 1 : 0;
				if (current.empty() && node.state != "State_Done" && node.state != "State_Idle")
					current = node.name;
			}
			const double seconds = (card.endedAt > 0.0 ? card.endedAt : ImGui::GetTime()) - card.startedAt;
			char timeText[32] = {};
			if (card.endedAt > 0.0)
				std::snprintf(timeText, sizeof(timeText), "%.1f s", seconds);
			else
				std::snprintf(timeText, sizeof(timeText), "%02d:%02d", static_cast<int>(seconds) / 60, static_cast<int>(seconds) % 60);
			std::string progress;
			if (phase == CardPhase::Queued)
				progress = "waits for " + card.queuedBehind;
			else if (phase == CardPhase::Checking)
				progress = "checking APACE before the start";
			else if ((phase == CardPhase::Running || phase == CardPhase::Paused) && total > 0)
				progress = "node " + std::to_string((std::min)(done + 1, total)) + " of " + std::to_string(total) + (current.empty() ? "" : " \xC2\xB7 " + current) + " \xC2\xB7 " + timeText;
			else if (card.finished && total > 0)
				progress = std::to_string(done) + " of " + std::to_string(total) + " nodes done" + (current.empty() ? "" : " \xC2\xB7 ended at " + current) + " \xC2\xB7 " + timeText;
			ImGui::TextDisabled("%s", progress.empty() ? " " : progress.c_str());
		}

		// Several processes fit, or none was named: pick one. Otherwise the nodes of the process, live.
		const bool mustPick = process.empty() || (mine && !report->choices.empty() && report->process.empty());
		// A name APACE does not list, by the names fetched at connect: offer the closest ones instead of the whole list.
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		std::vector<std::string> closest;
		if (!wanted.empty() && catalog->Known() && SuggestApaceProcesses(wanted, catalog->names, 1).empty())
			closest = ClosestApaceProcesses(wanted, catalog->names, 3);
		else if (!wanted.empty() && catalog->Known() && !catalog->Has(wanted) && mine && report->process.empty())
			closest = ClosestApaceProcesses(wanted, catalog->names, 3);
		const float listHeight = theme.metrics.Scaled(150.0f);
		BeginSteadyHeight("apaceCardBody");
		if (!closest.empty())
		{
			ImGui::Text("APACE has no process called %s. Did you mean ...?", wanted.c_str());
			lastDidYouMean.clear();
			for (const std::string& name : closest)
			{
				lastDidYouMean += (lastDidYouMean.empty() ? "" : ",") + name;
				if (MotionButton((name + "##apaceDidYouMean").c_str()))
				{
					picked = name;   // the card runs this one from now on
					card.hasReport = false;
					card.nodes = ApaceProcessDetail();
					liveCard = index;
					hasLiveCard = true;
					service->Watch(name);
				}
				ImGui::SameLine();
			}
			ImGui::NewLine();
			ImGui::Dummy(ImVec2(0.0f, listHeight - ImGui::GetFrameHeightWithSpacing() * 2.0f));
		}
		else if (mustPick)
		{
			ImGui::TextDisabled("Which process?");
			if (DrawProcessList(theme, snapshot->processes, picked, listHeight))
			{
				liveCard = index;
				hasLiveCard = true;
				card.nodes = ApaceProcessDetail();
				service->Watch(picked);
			}
		}
		else if (card.showReport && card.finished)
		{
			DrawCardReport(theme, card, process, listHeight);
		}
		else if (IntegrationRunGoes() && card.nodes.nodes.empty())
		{
			// The link's one connection is busy with an integration run, which watches its own process.
			ImGui::BeginChild("##apaceCardBusy", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders);
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), ICON_FA_FLASK "  Integration run in progress: the nodes of this process show when it is over.");
			ImGui::EndChild();
		}
		else
		{
			DrawNodeList(theme, card.nodes, listHeight);
		}
		EndSteadyHeight(listHeight);

		const bool over = phase == CardPhase::Ready || phase == CardPhase::Done || phase == CardPhase::Failed || phase == CardPhase::Stopped;
		if (over)
		{
			ImGui::BeginDisabled(process.empty());
			// While APACE's window is held the same button is the retry.
			const char* runLabel = snapshot->stalled ? ICON_FA_ROTATE "  Retry##apaceCardRun" : phase == CardPhase::Ready ? ICON_FA_PLAY "  Run##apaceCardRun"
				: ICON_FA_PLAY "  Run again##apaceCardRun";
			if (MotionButton(runLabel))
				StartOrQueue(index, process);
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::BeginDisabled(!snapshot->reachable);
			if (MotionButton(ICON_FA_ROTATE_LEFT "  Reset all##apaceCardReset"))
				service->RequestCommand("process.resetall");
			ImGui::EndDisabled();
			if (card.finished)
			{
				ImGui::SameLine();
				if (MotionButton(card.showReport ? "Nodes##apaceCardReport" : "Report##apaceCardReport"))
					card.showReport = !card.showReport;
			}
			card.confirmAbort = false;
		}
		else if (phase == CardPhase::Queued)
		{
			if (MotionButton("Don't wait##apaceCardUnqueue"))
			{
				card.queued = false;
				runQueue.erase(std::remove(runQueue.begin(), runQueue.end(), index), runQueue.end());
			}
		}
		else if (phase == CardPhase::Checking)
		{
			ImGui::BeginDisabled();
			MotionButton(ICON_FA_PLAY "  Run##apaceCardRun");   // the line above says why: APACE is being checked
			ImGui::EndDisabled();
		}
		else
		{
			if (phase == CardPhase::Running)
			{
				if (MotionButton(ICON_FA_PAUSE "  Pause##apaceCardPause"))
					service->RequestCommand("process.pause " + process);
			}
			else
			{
				if (MotionButton(ICON_FA_PLAY "  Continue##apaceCardContinue"))
					service->RequestCommand("process.continue " + process);
				ImGui::SameLine();
				if (MotionButton(ICON_FA_FORWARD_STEP "  Step##apaceCardStep"))
					service->RequestCommand("process.step " + process);
			}
			// Stop goes at once; Abort asks first, inside the card.
			ImGui::SameLine();
			if (MotionButton(ICON_FA_STOP "  Stop##apaceCardStop"))
			{
				StopFromCard(process, false, *snapshot);
				EndRunAsStopped(card);
			}
			ImGui::SameLine();
			if (MotionButton("Abort##apaceCardAbort"))
				card.confirmAbort = true;
		}
		ImGui::SameLine();
		if (card.confirmAbort)
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "Abort every axis now?");
			ImGui::SameLine();
			if (MotionButton("Abort##apaceCardAbortYes"))
			{
				StopFromCard(process, true, *snapshot);
				EndRunAsStopped(card);
			}
			ImGui::SameLine();
			if (MotionButton("Keep running##apaceCardAbortNo"))
				card.confirmAbort = false;
		}
		else if (!snapshot->stillActive.empty())
		{
			// APACE still holds an execution that is over: say which, and offer the reset that clears it.
			std::string names;
			for (const std::string& name : snapshot->stillActive)
				names += (names.empty() ? "" : ", ") + name;
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "APACE still has %s active", names.c_str());
			ImGui::SameLine();
			if (MotionButton("Reset##apaceCardResetActive"))
				for (const std::string& name : snapshot->stillActive)
					service->RequestCommand("process.reset " + name);
		}
		else
		{
			ImGui::TextDisabled(snapshot->reachable ? "state polled" : "waiting for APACE");
		}

		// One reserved line for why it stopped or did not start, so the card keeps its height.
		const std::string failure = snapshot->stalled ? std::string(kApaceStalledText) : !card.note.empty() ? card.note : mine ? report->failure : std::string();
		TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", failure.empty() ? " " : failure.c_str());
		EndCard(theme);
		ImGui::PopID();
		DrawConnectWindow(theme);
	}

	void GUI_RedSquirrelApaceLink::OpenConnect(ConnectPhase phase)
	{
		service->ClearStartProblem();
		connectPhase = phase;
		connectSince = ImGui::GetTime();
		connectFocus = true;
	}

	void GUI_RedSquirrelApaceLink::DrawConnectWindow(const RedSquirrelTheme& theme)
	{
		if (connectPhase == ConnectPhase::Hidden || connectDrawnFrame == ImGui::GetFrameCount())
			return;
		connectDrawnFrame = ImGui::GetFrameCount();
		service->Show();
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		const double now = ImGui::GetTime();
		// The whole of it takes under two seconds when APACE answers at once: 0.6 s of reaching, 1.1 s of being glad.
		if (connectPhase == ConnectPhase::Connecting)
		{
			const std::string problem = service->LastStartProblem();
			if (snapshot->reachable && now - connectSince > 0.6)
			{
				connectPhase = ConnectPhase::Connected;
				connectSince = now;
			}
			else if (!snapshot->reachable && !problem.empty() && now - connectSince > 0.5)
			{
				connectPhase = ConnectPhase::Failed;
				connectSince = now;
			}
		}
		else if (connectPhase == ConnectPhase::Connected && now - connectSince > 1.1)
		{
			connectPhase = ConnectPhase::Hidden;
			return;
		}
		const float since = static_cast<float>(now - connectSince);

		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const ImVec2 size(theme.metrics.Scaled(400.0f), theme.metrics.Scaled(236.0f));
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(size);
		if (connectFocus)
			ImGui::SetNextWindowFocus();
		connectFocus = false;
		if (ImGui::Begin("Connect to APACE##apaceConnect", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings
			| ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoScrollbar))
		{
			if (drawingPlaceFrame == ImGui::GetFrameCount())
				ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());   // the APACE place keeps itself in front: this window goes over it
			// The picture: the squirrel on the left, APACE on the right, and what travels between them.
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float width = ImGui::GetContentRegionAvail().x;
			const float figure = theme.metrics.Scaled(76.0f);
			const float rowHeight = theme.metrics.Scaled(92.0f);
			const bool connected = connectPhase == ConnectPhase::Connected;
			const bool failed = connectPhase == ConnectPhase::Failed;
			const squirrel::State pose = connected ? squirrel::State::Done : failed ? squirrel::State::Failed
				: connectPhase == ConnectPhase::Connecting ? squirrel::State::Working : squirrel::State::Idle;
			DrawSquirrel(drawList, ImVec2(origin.x + theme.metrics.Scaled(6.0f), origin.y + (rowHeight - figure) * 0.5f), figure, pose, theme, now, since);

			// APACE's side: a plain badge that swells once when the connection is there.
			const float swell = connected ? 1.0f + 0.14f * std::sin(3.14159f * (std::min)(since / 0.45f, 1.0f)) : 1.0f;
			const ImVec2 badgeHalf(theme.metrics.Scaled(54.0f) * swell, theme.metrics.Scaled(24.0f) * swell);
			const ImVec2 badgeCentre(origin.x + width - theme.metrics.Scaled(64.0f), origin.y + rowHeight * 0.5f);
			const ImU32 tone = ImGui::GetColorU32(ToVec4(theme.Get(connected ? Token::Success : failed ? Token::Error : Token::Accent)));
			const ImU32 quiet = ImGui::GetColorU32(ToVec4(theme.Get(Token::TextMuted)));
			drawList->AddRectFilled(ImVec2(badgeCentre.x - badgeHalf.x, badgeCentre.y - badgeHalf.y), ImVec2(badgeCentre.x + badgeHalf.x, badgeCentre.y + badgeHalf.y),
				ImGui::GetColorU32(ToVec4(theme.Get(Token::Surface1))), theme.metrics.Scaled(10.0f));
			drawList->AddRect(ImVec2(badgeCentre.x - badgeHalf.x, badgeCentre.y - badgeHalf.y), ImVec2(badgeCentre.x + badgeHalf.x, badgeCentre.y + badgeHalf.y), tone,
				theme.metrics.Scaled(10.0f), 0, theme.metrics.Scaled(2.0f));
			const ImVec2 nameSize = ImGui::CalcTextSize("APACE");
			drawList->AddText(ImVec2(badgeCentre.x - nameSize.x * 0.5f, badgeCentre.y - nameSize.y * 0.5f), tone, "APACE");

			// Between them: dots on their way while connecting, one solid line once connected, a gap when it failed.
			const float from = origin.x + figure + theme.metrics.Scaled(18.0f);
			const float to = badgeCentre.x - badgeHalf.x - theme.metrics.Scaled(12.0f);
			const float lineY = origin.y + rowHeight * 0.5f;
			if (connected)
			{
				const float reach = (std::min)(since / 0.25f, 1.0f);
				drawList->AddLine(ImVec2(from, lineY), ImVec2(from + (to - from) * reach, lineY), tone, theme.metrics.Scaled(3.0f));
			}
			else
			{
				const int dots = 6;
				for (int dot = 0; dot < dots; ++dot)
				{
					float along = static_cast<float>(dot) / static_cast<float>(dots);
					if (connectPhase == ConnectPhase::Connecting)
						along = std::fmod(along + static_cast<float>(now - connectSince) / 0.9f, 1.0f);   // one crossing in 0.9 s
					if (failed && dot >= dots / 2)
						continue;   // the dots stop half way
					const float bright = connectPhase == ConnectPhase::Connecting ? 0.35f + 0.65f * along : 0.45f;
					ImVec4 colour = ToVec4(theme.Get(failed ? Token::Error : connectPhase == ConnectPhase::Connecting ? Token::Accent : Token::TextMuted));
					colour.w *= bright;
					drawList->AddCircleFilled(ImVec2(from + (to - from) * along, lineY), theme.metrics.Scaled(3.5f), ImGui::GetColorU32(colour));
				}
			}
			(void)quiet;
			ImGui::Dummy(ImVec2(width, rowHeight));

			// One line of text, always the same height, then the buttons.
			const std::string port = std::to_string(linkPort.load());
			const std::string problem = service->LastStartProblem();
			const std::string line = connectPhase == ConnectPhase::Ask ? "Start APACE with remote control on port " + port + " and connect?"
				: connectPhase == ConnectPhase::Connecting ? "Reaching APACE on port " + port + " ..."
				: connected ? std::string("Connected to APACE.") : (problem.empty() ? std::string("APACE could not be reached.") : problem);
			ImGui::BeginChild("##apaceConnectText", ImVec2(0.0f, theme.metrics.Scaled(54.0f)));
			TextColoredWrapped(ToVec4(theme.Get(connected ? Token::Success : failed ? Token::Error : Token::Text)), "%s", line.c_str());
			ImGui::EndChild();
			if (connectPhase == ConnectPhase::Ask)
			{
				if (MotionButton(ICON_FA_PLUG "  Connect##apaceConnectYes"))
				{
					OpenConnect(ConnectPhase::Connecting);
					Ask([](ApaceLinkService& link) { link.RequestStart(); });
				}
				ImGui::SameLine();
				if (MotionButton("Cancel##apaceConnectNo"))
					connectPhase = ConnectPhase::Hidden;
			}
			else if (!connected)
			{
				if (MotionButton(failed ? "Close##apaceConnectClose" : "Hide##apaceConnectClose"))
					connectPhase = ConnectPhase::Hidden;   // hiding does not stop the start; the page shows how it goes
			}
		}
		ImGui::End();
	}

	void GUI_RedSquirrelApaceLink::DrawPage(const RedSquirrelTheme& theme)
	{
		service->Show();
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		ImGui::Spacing();
		ImGui::TextUnformatted("APACE link");
		DrawStateChips(theme, *snapshot);

		// The setup of the link only; the processes, the axes and the logs are on the APACE place.
		ImGui::BeginChild("##apaceLeft", ImVec2(0.0f, theme.metrics.Scaled(190.0f)), ImGuiChildFlags_Borders);
		ImGui::TextUnformatted("Connection");
		ApaceRunner::ProgramChoice choice;
		{
			std::scoped_lock lock(*chosenMutex);
			choice = *chosen;
		}
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "Program: %s", choice.program.empty() ? "not looked up yet" : (choice.program + " (" + choice.from + ")").c_str());
		const std::string workspace = runner->State().workspace;
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "Workspace: %s", workspace.empty() ? "set when it starts" : workspace.c_str());
		ImGui::BeginDisabled(snapshot->reachable || (service->Busy() && runner->Active()));
		if (MotionButton(ICON_FA_PLAY "  Start##apaceStart"))
			OpenConnect(ConnectPhase::Ask);   // the small window asks, starts APACE and shows the connection
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!snapshot->reachable);
		if (MotionButton(ICON_FA_POWER_OFF "  Close##apaceClose"))
			service->RequestClose(false);
		ImGui::SameLine();
		if (MotionButton(ICON_FA_ROTATE "  Restart##apaceRestart"))
			Ask([](ApaceLinkService& link) { link.RequestClose(true); });
		ImGui::EndDisabled();
		if (openPlace)
		{
			ImGui::SameLine();
			if (MotionButton("Open the APACE page##apaceOpenPlace"))
				openPlace();
		}
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "Close and Restart ask APACE what is unsaved first.");
		DrawCloseState(theme);
		const std::string startProblem = service->LastStartProblem();
		if (!startProblem.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", startProblem.c_str());
		ImGui::EndChild();
		DrawConnectWindow(theme);
	}

	// ---- The APACE place ----

	namespace
	{
		// One texture per picture, made on first use; null when it could not be read.
		ImTextureData* PlacePicture(int which)
		{
			static ImTextureData* textures[4] = {};
			static bool tried[4] = {};
			if (tried[which])
				return textures[which];
			tried[which] = true;
			static const unsigned char* const kBytes[4] = { ApaceIconDefault, ApaceIconSimulation, ApaceIconRun, ApaceIconError };
			static const unsigned int kSizes[4] = { ApaceIconDefaultSize, ApaceIconSimulationSize, ApaceIconRunSize, ApaceIconErrorSize };
			std::vector<unsigned char> rgba;
			int width = 0;
			int height = 0;
			if (!ReadPictureBytes(kBytes[which], kSizes[which], 512, rgba, width, height))
				return nullptr;
			ImTextureData* texture = IM_NEW(ImTextureData)();
			texture->Create(ImTextureFormat_RGBA32, width, height);
			std::copy(rgba.begin(), rgba.end(), texture->Pixels);
			texture->UseColors = true;
			ImGui::RegisterUserTexture(texture);
			textures[which] = texture;
			return texture;
		}

		std::string LowerText(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t");
			const std::size_t last = text.find_last_not_of(" \t");
			return (first == std::string::npos) ? std::string() : text.substr(first, last - first + 1);
		}

		constexpr const char* kNeedsNewer = "needs a newer APACE remote control";

		// True when a free-text line of graph.problems names the process: the name with no letter, digit or underscore after it.
		bool Mentions(const std::string& line, const std::string& name)
		{
			for (std::size_t at = line.find(name); at != std::string::npos; at = line.find(name, at + 1))
			{
				const std::size_t after = at + name.size();
				const bool wordEnds = after >= line.size() || !(std::isalnum(static_cast<unsigned char>(line[after])) || line[after] == '_');
				const bool wordStarts = at == 0 || !(std::isalnum(static_cast<unsigned char>(line[at - 1])) || line[at - 1] == '_');
				if (wordEnds && wordStarts)
					return true;
			}
			return false;
		}

		// "fine", or what the graph check found: "3 dangling nodes", "1 dead end", "3 graph problems".
		std::string CheckLabel(const std::vector<ApaceGraphProblem>& problems)
		{
			if (problems.empty())
				return "fine";
			// One kind only: named ("3 dangling nodes", "1 dead end", "2 cycles"); several kinds, or "other": "4 graph problems".
			const std::string& kind = problems.front().kind;
			const bool oneKind = kind != "other" && std::all_of(problems.begin(), problems.end(), [&kind](const ApaceGraphProblem& problem) { return (problem.kind == kind); });
			const std::string count = std::to_string(problems.size());
			const bool one = problems.size() == 1;
			if (oneKind && kind == "dangling")
				return (count + (one ? " dangling node" : " dangling nodes"));
			if (oneKind && kind == "dead end")
				return (count + (one ? " dead end" : " dead ends"));
			if (oneKind && kind == "cycle")
				return (count + (one ? " cycle" : " cycles"));
			return (count + (one ? " graph problem" : " graph problems"));
		}
	}

	int GUI_RedSquirrelApaceLink::PlaceIconState(const ApaceLinkSnapshot& snapshot) const
	{
		if (!snapshot.reachable || snapshot.stalled)
			return 3;
		bool runs = !snapshot.app.running.empty();
		for (const auto& [index, card] : cards)
			runs = runs || card.awaitingEnd;
		if (runs)
			return 2;
		if (hasRunCard)
			if (const auto last = cards.find(runCard); last != cards.end() && static_cast<CardPhase>(last->second.phase) == CardPhase::Failed)
				return 3;   // the last run failed
		return (snapshot.app.known && snapshot.app.simulation) ? 1 : 0;
	}

	bool GUI_RedSquirrelApaceLink::DrawPlaceIcon(ImDrawList* drawList, ImVec2 topLeft, float size) const
	{
		ImTextureData* texture = PlacePicture(0);   // the rail always shows the APACE mark itself
		if (texture == nullptr)
			return false;
		const ImVec2 min(std::floor(topLeft.x), std::floor(topLeft.y));
		drawList->AddImage(texture->GetTexRef(), min, ImVec2(min.x + size, min.y + size));
		return true;
	}

	void GUI_RedSquirrelApaceLink::OpenCardFor(const std::string& process, bool start)
	{
		const std::size_t index = kPlaceCardBase + placeCardsMade++;
		placeCards.emplace_back(index, process);
		cards[index].wanted = process;
		homeChoices.clear();
		if (start)
			StartOrQueue(index, process);
	}

	// Home: the homing process, found by its name. One is run at once; of several the person picks.
	void GUI_RedSquirrelApaceLink::StartHome()
	{
		std::vector<std::string> homing;
		for (const std::string& name : service->Catalog()->names)
			if (LowerText(name).find("homing") != std::string::npos)
				homing.push_back(name);
		homeChoices.clear();
		if (homing.empty())
			placeNote = "APACE lists no process with Homing in its name.";
		else if (homing.size() == 1)
		{
			OpenCardFor(homing.front(), true);
			placeNote = "Home: " + homing.front();
		}
		else
		{
			homeChoices = homing;
			placeNote = "Several homing processes: pick one.";
		}
	}

	void GUI_RedSquirrelApaceLink::PlaceCommand(const std::string& line)
	{
		const std::string text = Trimmed(line);
		const std::string lower = LowerText(text);
		const std::size_t space = lower.find(' ');
		const std::string verb = lower.substr(0, space);
		const std::string rest = (space == std::string::npos) ? std::string() : Trimmed(text.substr(space + 1));
		homeChoices.clear();
		if (text.empty())
			return;
		if ((verb == "run" || verb == "start" || verb == "simulate") && !rest.empty())
		{
			OpenCardFor(rest, false);
			placeNote = "Card for " + rest + ": press Run on it.";
		}
		else if (verb == "home")
			StartHome();
		else if (verb == "axes")
		{
			service->RequestPoll();
			placeNote = "Axes: " + std::to_string(service->Snapshot()->axes.size()) + " listed, on the right.";
		}
		else if (verb == "errors")
		{
			logInfo = false;
			logWarn = false;
			logError = true;
			placeNote = "APACE's log shows errors only.";
		}
		else if (verb == "reset")
		{
			service->RequestCommand("process.resetall");
			placeNote = "Asked APACE to reset all processes.";
		}
		else
			placeNote = "Not an APACE command. Try: run <process>, home, axes, errors, reset.";
	}

	void GUI_RedSquirrelApaceLink::DrawCloseState(const RedSquirrelTheme& theme)
	{
		const std::shared_ptr<const ApaceCloseState> close = service->CloseState();
		const char* what = close->restart ? "restart" : "close";
		switch (close->phase)
		{
		case ApaceCloseState::Phase::Asking:
			ImGui::TextDisabled("Asking APACE what is unsaved...");
			break;
		case ApaceCloseState::Phase::Closing:
			ImGui::TextDisabled("Closing APACE...");
			break;
		case ApaceCloseState::Phase::Dirty:
		{
			std::string names;
			for (const std::string& module : close->modules)
				names += (names.empty() ? "" : ", ") + module;
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "APACE has unsaved changes: %s", names.c_str());
			if (MotionButton((std::string("Save and ") + what + "##apaceCloseSave").c_str()))
				service->AnswerClose(true);
			ImGui::SameLine();
			if (MotionButton((std::string("Discard and ") + what + "##apaceCloseDiscard").c_str()))
				service->AnswerClose(false);
			ImGui::SameLine();
			if (MotionButton("Cancel##apaceCloseCancel"))
				service->CancelClose();
			break;
		}
		case ApaceCloseState::Phase::AnswerInApace:
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", close->message.c_str());
			if (MotionButton("Stop waiting##apaceCloseCancel"))
				service->CancelClose();
			break;
		case ApaceCloseState::Phase::Failed:
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", close->message.c_str());
			break;
		case ApaceCloseState::Phase::Closed:
		case ApaceCloseState::Phase::None:
			break;
		}
	}

	// Left column: the processes, grouped as APACE groups them, each with Run and what its graph check found.
	void GUI_RedSquirrelApaceLink::DrawPlaceProcesses(const RedSquirrelTheme& theme, const ApaceLinkSnapshot& snapshot)
	{
		SectionTitle(theme, "Processes");
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_ROTATE "  Refresh##apaceRefresh"))
			Ask([](ApaceLinkService& link) { link.RequestRefresh(); });
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		ImGui::TextDisabled("%s", CatalogLabel(*catalog).c_str());
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##apaceProcSearch", "search a process", placeSearch, sizeof(placeSearch));
		const std::string wanted = LowerText(placeSearch);
		// The rows as APACE lists them now; without a connection the names kept from the last one, without a state.
		std::vector<ApaceProcessRow> rows = snapshot.processes;
		if (rows.empty())
			for (const std::string& name : catalog->names)
			{
				ApaceProcessRow kept;
				kept.name = name;
				rows.push_back(kept);
			}
		std::vector<std::string> groups;
		for (const ApaceProcessRow& row : rows)
			if (std::find(groups.begin(), groups.end(), row.group) == groups.end())
				groups.push_back(row.group);
		std::sort(groups.begin(), groups.end(), [](const std::string& left, const std::string& right)
		{
			return ((left == "Global") != (right == "Global")) ? (left == "Global") : (left < right);   // Global first, as in APACE
		});
		ImGui::BeginChild("##apacePlaceProcessRows", ImVec2(0.0f, 0.0f));
		if (rows.empty())
			ImGui::TextDisabled("No process listed. Connect once to fill the list.");
		for (const std::string& group : groups)
		{
			if (groups.size() > 1 || !group.empty())
				ImGui::TextDisabled("%s", group.empty() ? "Other" : group.c_str());
			for (const ApaceProcessRow& row : rows)
			{
				if (row.group != group || (!wanted.empty() && LowerText(row.name).find(wanted) == std::string::npos))
					continue;
				ImGui::PushID(row.name.c_str());
				if (ChipButton(theme, ICON_FA_PLAY "##apaceRowRun"))
					OpenCardFor(row.name, true);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Run %s in simulation", row.name.c_str());
				ImGui::SameLine();
				ImGui::TextColored(ToVec4(theme.Get(row.state.empty() ? Token::TextMuted : StateTone(row.state))), ICON_FA_CIRCLE);
				if (ImGui::IsItemHovered() && !row.state.empty())
					ImGui::SetTooltip("%s", ApaceStateLabel(row.state).c_str());
				ImGui::SameLine();
				ImGui::TextUnformatted(row.name.c_str());
				if (const auto check = snapshot.checks.find(row.name); snapshot.checkSupported && check != snapshot.checks.end())
				{
					ImGui::SameLine();
					Chip(theme, CheckLabel(check->second) + "##apaceRowCheck", check->second.empty() ? Token::Success : Token::Warning);
					if (!check->second.empty() && ImGui::IsItemHovered())
					{
						std::string list;
						for (const ApaceGraphProblem& problem : check->second)
							list += (list.empty() ? "" : "\n") + (problem.kind == "other" ? problem.node : problem.kind + ": " + problem.node);
						ImGui::SetTooltip("%s", list.c_str());
					}
					ImGui::NewLine();
				}
				else if (!snapshot.checkSupported && snapshot.graphLinesKnown)
				{
					// Until APACE has process.check: the lines of graph.problems that name this process.
					std::string list;
					std::size_t count = 0;
					for (const std::string& line : snapshot.graphLines)
						if (Mentions(line, row.name))
						{
							list += (list.empty() ? "" : "\n") + line;
							++count;
						}
					if (count > 0 || snapshot.graphLines.empty())
					{
						ImGui::SameLine();
						Chip(theme, (count > 0 ? std::to_string(count) + (count == 1 ? " graph problem" : " graph problems") : std::string("fine")) + "##apaceRowCheck",
							count > 0 ? Token::Warning : Token::Success);
						if (count > 0 && ImGui::IsItemHovered())
							ImGui::SetTooltip("%s", list.c_str());
						ImGui::NewLine();
					}
				}
				ImGui::PopID();
			}
		}
		if (snapshot.reachable && !snapshot.checkSupported && snapshot.graphLinesKnown)
		{
			// What graph.problems says without naming a process listed here.
			std::string other;
			std::size_t count = 0;
			for (const std::string& line : snapshot.graphLines)
				if (std::none_of(rows.begin(), rows.end(), [&line](const ApaceProcessRow& row) { return Mentions(line, row.name); }))
				{
					other += (other.empty() ? "" : "\n") + line;
					++count;
				}
			if (count > 0)
			{
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%d more graph problem(s), hover to read", static_cast<int>(count));
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", other.c_str());
			}
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Graph problems as APACE's graph.problems gives them; a check per process %s.", kNeedsNewer);
		}
		else if (snapshot.reachable && !snapshot.checkSupported)
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Graph checks: %s", kNeedsNewer);
		ImGui::EndChild();
	}

	// Right column: the axes, APACE's own log, and what RedSquirrel sent. All read only.
	void GUI_RedSquirrelApaceLink::DrawPlaceSide(const RedSquirrelTheme& theme, const ApaceLinkSnapshot& snapshot)
	{
		SectionTitle(theme, "Axes");
		if (snapshot.axes.empty())
			ImGui::TextDisabled("%s", snapshot.reachable ? "APACE lists no axis." : "Not connected.");
		else if (ImGui::BeginTable("##apacePlaceAxes", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH))
		{
			ImGui::TableSetupColumn("Axis", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Position", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(80.0f));
			ImGui::TableSetupColumn("Homed", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(56.0f));
			ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(80.0f));
			ImGui::TableHeadersRow();
			for (const ApaceAxisRow& axis : snapshot.axes)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(axis.name.c_str());
				if (axis.mode == "hw")
				{
					ImGui::SameLine();
					ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "on hardware");
				}
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(axis.position.empty() ? "-" : axis.position.c_str());
				ImGui::TableNextColumn();
				ImGui::TextColored(ToVec4(theme.Get(axis.homed == "yes" ? Token::Success : axis.homed == "no" ? Token::Warning : Token::TextMuted)), "%s",
					axis.homed.empty() ? "-" : axis.homed.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(axis.state.empty() ? "-" : axis.state.c_str());
			}
			ImGui::EndTable();
		}
		ImGui::Spacing();
		SectionTitle(theme, "APACE log");
		const float sentHeight = theme.metrics.Scaled(110.0f);
		if (!snapshot.logSupported)
		{
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "The log %s.", kNeedsNewer);
		}
		else
		{
			ImGui::Checkbox("INFO##apaceLogInfo", &logInfo);
			ImGui::SameLine();
			ImGui::Checkbox("WARN##apaceLogWarn", &logWarn);
			ImGui::SameLine();
			ImGui::Checkbox("ERROR##apaceLogError", &logError);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputTextWithHint("##apaceLogSearch", "search the log", placeLogSearch, sizeof(placeLogSearch));
			const std::string wanted = LowerText(placeLogSearch);
			const float logHeight = (std::max)(theme.metrics.Scaled(90.0f), ImGui::GetContentRegionAvail().y - sentHeight - ImGui::GetFrameHeightWithSpacing() * 2.0f);
			ImGui::BeginChild("##apacePlaceLog", ImVec2(0.0f, logHeight), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
			std::size_t shown = 0;
			for (const ApaceLogLine& line : snapshot.apaceLog)
			{
				const bool error = line.level == "ERROR";
				const bool warning = line.level == "WARN";
				if ((error && !logError) || (warning && !logWarn) || (!error && !warning && !logInfo))
					continue;
				if (!wanted.empty() && LowerText(line.text).find(wanted) == std::string::npos)
					continue;
				++shown;
				ImGui::TextColored(ToVec4(theme.Get(error ? Token::Error : warning ? Token::Warning : Token::TextMuted)), "%s %s", ApaceLogClock(line.time).c_str(), line.level.c_str());
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", line.time.c_str());
				ImGui::SameLine();
				ImGui::TextUnformatted(line.text.c_str());
			}
			if (shown == 0)
				ImGui::TextDisabled("%s", snapshot.apaceLog.empty() ? "No line yet." : "No line fits the filters.");
			if (shown != logShownCount && logStickToEnd)
				ImGui::SetScrollHereY(1.0f);
			logShownCount = shown;
			logStickToEnd = (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2.0f);
			ImGui::EndChild();
		}
		SectionTitle(theme, "Sent by RedSquirrel");
		ImGui::BeginChild("##apacePlaceSent", ImVec2(0.0f, 0.0f));
		if (ImGui::BeginTable("##apaceLogTable", 3, ImGuiTableFlags_RowBg))
		{
			ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(62.0f));
			ImGui::TableSetupColumn("Sent", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthStretch);
			for (auto record = snapshot.log.rbegin(); record != snapshot.log.rend(); ++record)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextDisabled("%s", ClockText(record->at).c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(record->sent.c_str());   // as asked; the wire word may differ
				ImGui::TableNextColumn();
				const Token tone = (record->outcome == ApaceCommandOutcome::Confirmed) ? Token::Success : (record->outcome == ApaceCommandOutcome::Refused) ? Token::Error : Token::Warning;
				TextColoredWrapped(ToVec4(theme.Get(tone)), "%s: %s", ApaceCommandOutcomeName(record->outcome), record->detail.c_str());
			}
			ImGui::EndTable();
		}
		ImGui::EndChild();
	}

	void GUI_RedSquirrelApaceLink::DrawPlace(const RedSquirrelTheme& theme)
	{
		UpdateCards();
		service->ShowPage();
		drawingPlaceFrame = ImGui::GetFrameCount();
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		if (placeCheckAsked != catalog->names.size())
		{
			service->CheckProcesses(catalog->names);   // one graph check per poll, each process once per connection
			placeCheckAsked = catalog->names.size();
		}
		placeShownOnce = true;
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
		ImGui::SetNextWindowSize(viewport->WorkSize, ImGuiCond_Always);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(20.0f), theme.metrics.Scaled(12.0f)));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
			| ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
		const bool shownNow = ImGui::Begin("APACE###RedSquirrel/Apace", nullptr, flags);
		ImGui::PopStyleVar();
		ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
		if (!shownNow)
		{
			ImGui::End();
			return;
		}
		{
			const StyleScope style(theme);
			// Header: the picture by state, the connection, then the machine state, the user, simulation and the version.
			const float pictureSize = theme.metrics.Scaled(40.0f);
			if (ImTextureData* picture = PlacePicture(PlaceIconState(*snapshot)); picture != nullptr)
				ImGui::Image(picture->GetTexRef(), ImVec2(pictureSize, pictureSize));
			else
				ImGui::Dummy(ImVec2(pictureSize, pictureSize));
			ImGui::SameLine();
			ImGui::BeginGroup();
			ImGui::TextUnformatted("APACE");
			const std::string connection = std::string("Remote Control: ") + (snapshot->reachable ? (snapshot->stalled ? "Not responding" : "Connected") : "Not connected")
				+ " \xC2\xB7 port " + std::to_string(linkPort.load());
			ImGui::TextColored(ToVec4(theme.Get(snapshot->reachable && !snapshot->stalled ? Token::TextSecondary : Token::Warning)), "%s", connection.c_str());
			ImGui::EndGroup();
			ImGui::SameLine(0.0f, theme.metrics.Scaled(24.0f));
			ImGui::BeginGroup();
			DrawStateChips(theme, *snapshot);
			if (snapshot->reachable && snapshot->info.known)
			{
				Chip(theme, (snapshot->info.machine.empty() ? std::string("state unknown") : snapshot->info.machine) + "##apacePlaceMachine",
					ApaceMachineHasAlarm(snapshot->info.machine) ? Token::Error : (snapshot->info.machine == "Idle" || snapshot->info.machine == "Ready") ? Token::Success : Token::Info);
				Chip(theme, "user " + (snapshot->info.user.empty() ? std::string("nobody") : snapshot->info.user) + "##apacePlaceUser", snapshot->info.user.empty() ? Token::Warning : Token::TextMuted);
				Chip(theme, "APACE " + (snapshot->info.version.empty() ? std::string("version unknown") : snapshot->info.version) + "##apacePlaceVersion", Token::TextMuted);
			}
			else if (snapshot->reachable && !snapshot->infoSupported)
			{
				Chip(theme, std::string("machine state, user and version: ") + kNeedsNewer + "##apacePlaceOld", Token::TextMuted);
			}
			if (snapshot->reachable && snapshot->app.known)
			{
				// The global simulation switch. The link switches it on; off again only when it puts APACE back before a close.
				if (snapshot->app.simulation)
					Chip(theme, "global simulation on##apacePlaceSim", Token::Success);
				else if (ChipButton(theme, "Switch global simulation on##apacePlaceSimOn"))
					service->RequestCommand("sim.on");
			}
			ImGui::NewLine();
			ImGui::EndGroup();
			// What the person has to do in APACE itself before RedSquirrel can work with it.
			if (snapshot->reachable && snapshot->app.known && !snapshot->app.loggedIn)
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_USER "  Nobody is logged in: log in to APACE.");
			if (const std::vector<std::string> unsaved = service->UnsavedAtStart(); !unsaved.empty())
			{
				std::string names;
				for (const std::string& module : unsaved)
					names += (names.empty() ? "" : ", ") + module;
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_FLOPPY_DISK "  APACE had unsaved changes before RedSquirrel started: save them in APACE (%s).", names.c_str());
			}
			ImGui::Separator();

			const float footerHeight = ImGui::GetFrameHeightWithSpacing() * 2.6f;
			const float bodyHeight = (std::max)(theme.metrics.Scaled(200.0f), ImGui::GetContentRegionAvail().y - footerHeight);
			const float total = ImGui::GetContentRegionAvail().x;
			const float leftWidth = (std::max)(theme.metrics.Scaled(260.0f), total * 0.24f);
			const float rightWidth = (std::max)(theme.metrics.Scaled(330.0f), total * 0.30f);
			ImGui::BeginChild("##apacePlaceLeft", ImVec2(leftWidth, bodyHeight), ImGuiChildFlags_Borders);
			DrawPlaceProcesses(theme, *snapshot);
			ImGui::EndChild();

			// Middle: the APACE command bar, a small Ask that only knows APACE, and the run cards under it.
			ImGui::SameLine();
			ImGui::BeginChild("##apacePlaceMiddle", ImVec2((std::max)(theme.metrics.Scaled(300.0f), total - leftWidth - rightWidth - theme.metrics.Scaled(16.0f)), bodyHeight), ImGuiChildFlags_Borders);
			SectionTitle(theme, "APACE command");
			const float homeWidth = theme.metrics.Scaled(96.0f);
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - homeWidth - ImGui::GetStyle().ItemSpacing.x);
			bool submitted = ImGui::InputTextWithHint("##apaceCommand", "run <process>, home, axes, errors, reset", placeCommand, sizeof(placeCommand), ImGuiInputTextFlags_EnterReturnsTrue);
			const bool commandActive = ImGui::IsItemActive();
			if (submitted)
				ImGui::SetKeyboardFocusHere(-1);   // the bar keeps the cursor for the next command
			submitted = DrawRunSuggestions(theme, placeCommand, sizeof(placeCommand), commandActive, submitted) || submitted;   // the same names as in Ask
			ImGui::SameLine();
			if (MotionButton(ICON_FA_HOUSE "  Home##apacePlaceHome", ImVec2(homeWidth, 0.0f)))
				StartHome();
			if (submitted)
			{
				PlaceCommand(placeCommand);
				placeCommand[0] = '\0';
			}
			ImGui::TextDisabled("%s", placeNote.empty() ? " " : placeNote.c_str());
			for (const std::string& name : homeChoices)
			{
				if (MotionButton((name + "##apaceHomeChoice").c_str()))
				{
					OpenCardFor(name, true);
					placeNote = "Home: " + name;
					break;
				}
				ImGui::SameLine();
			}
			if (!homeChoices.empty())
				ImGui::NewLine();
			ImGui::BeginChild("##apacePlaceCards", ImVec2(0.0f, 0.0f));
			if (placeCards.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "Type run and a process name, or press the Run button of a process on the left. Every run is in simulation only.");
			drawingPlace = true;
			for (auto shown = placeCards.rbegin(); shown != placeCards.rend(); ++shown)
				DrawRunCard(theme, shown->second, shown->first);   // newest first
			drawingPlace = false;
			ImGui::EndChild();
			ImGui::EndChild();

			ImGui::SameLine();
			ImGui::BeginChild("##apacePlaceRight", ImVec2(0.0f, bodyHeight), ImGuiChildFlags_Borders);
			DrawPlaceSide(theme, *snapshot);
			ImGui::EndChild();

			// Footer: restart and close, both asking APACE what is unsaved first, and the past run reports.
			ImGui::BeginDisabled(!snapshot->reachable && !runner->Active());
			if (MotionButton(ICON_FA_ROTATE "  Restart APACE##apacePlaceRestart"))
				Ask([](ApaceLinkService& link) { link.RequestClose(true); });
			ImGui::SameLine();
			if (MotionButton(ICON_FA_POWER_OFF "  Close APACE##apacePlaceClose"))
				service->RequestClose(false);
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::BeginDisabled(snapshot->reachable);
			if (MotionButton(ICON_FA_PLAY "  Connect##apacePlaceConnect"))
				OpenConnect(ConnectPhase::Ask);
			ImGui::EndDisabled();
			if (openReports)
			{
				ImGui::SameLine();
				if (MotionButton(ICON_FA_FILE_LINES "  Reports##apacePlaceReports"))
					openReports();
			}
			ImGui::SameLine();
			ImGui::BeginGroup();
			DrawCloseState(theme);
			ImGui::EndGroup();
		}
		ImGui::End();
		DrawConnectWindow(theme);
	}
}

#endif

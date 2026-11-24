#pragma once

// The APACE link in the app: the process and node panel, the "run the process" card in Ask and the APACE page.
// Everything here exists only in a build with REDSQUIRREL_WITH_APACE_LINK; the offline build compiles none of it.
#ifdef REDSQUIRREL_WITH_APACE_LINK

#include <deque>
#include <map>
#include <memory>
#include <string>

#include "GUI_RedSquirrelWidgets.h"
#include "RedSquirrelApaceLinkService.h"
#include "RedSquirrelUiBackground.h"

namespace redsquirrel
{
	class GUI_RedSquirrelApaceLink
	{
	public:
		static GUI_RedSquirrelApaceLink& Instance();

		// The one runner of the app: Settings > Run APACE and the link start and stop the same program.
		const std::shared_ptr<ApaceRunner>& Runner() const { return runner; }
		ApaceLinkService& Service() { return *service; }

		// The shared panel: the same two lists on the chat card and on the APACE page. Heights are fixed, so nothing
		// moves when the state arrives. DrawProcessList returns true when a row was picked.
		static bool DrawProcessList(const RedSquirrelTheme& theme, const std::vector<ApaceProcessRow>& processes, std::string& selected, float height);
		static void DrawNodeList(const RedSquirrelTheme& theme, const ApaceProcessDetail& detail, float height);

		// The card under "run <process>" in Ask: steps, live node states, Run, Pause, Reset all.
		void DrawRunCard(const RedSquirrelTheme& theme, const std::string& asked, std::size_t index);
		// Settings > Run APACE: only the setup of the link (program, workspace, Start, Close, Restart).
		void DrawPage(const RedSquirrelTheme& theme);
		// The APACE place of the rail: header with the state, the processes with their graph checks, the APACE command
		// bar with the run cards, the axes, APACE's log, and Close and Restart.
		void DrawPlace(const RedSquirrelTheme& theme);
		// The rail's picture for the place, by state: connected and in simulation, a process running, or an error.
		// False when the picture could not be drawn (the rail then shows a glyph).
		bool DrawPlaceIcon(ImDrawList* drawList, ImVec2 topLeft, float size) const;
		void SetOpenPlace(std::function<void()> open) { openPlace = std::move(open); }
		void SetOpenReports(std::function<void()> open) { openReports = std::move(open); }
		// One line typed into the APACE command bar: run <process>, home, axes, errors, reset.
		void PlaceCommand(const std::string& line);
		// The small window that connects to APACE: asks (from the Start button), shows the squirrel reaching APACE while
		// it starts and answers, a short happy moment when connected, then closes by itself. Drawn once per frame.
		void DrawConnectWindow(const RedSquirrelTheme& theme);

		// Reads the Settings, finds the program off the UI thread, then hands the request to the service.
		void Ask(std::function<void(ApaceLinkService&)> request);
		// The action apace.run: the newest card for that process, when there is one, becomes the card of this run.
		void RunProcess(const std::string& process);

		// The process names the link knows (fetched at connect or on Refresh, else kept from the last connect).
		std::vector<std::string> ProcessNames() const { return service->Catalog()->names; }
		// Ask's input: while "run <name>" is typed, a list of matching processes above the input. With submitted (Enter)
		// a part of a name is completed to the first match. True when a name was clicked: the input holds
		// "run <name>" and is to be sent as if Enter had been pressed.
		bool DrawRunSuggestions(const RedSquirrelTheme& theme, char* input, std::size_t size, bool inputActive, bool submitted);
		// A Call step's Process property in Tests > Integration: a dropdown of the names, free text still allowed, and
		// a chip when the name is not in the list (a warning, not an error).
		void DrawProcessProperty(const RedSquirrelTheme& theme, std::string& value);
		// The one APACE status chip, the same in the top bar, on the run cards, on the APACE section and in the Link
		// header of Tests > Integration: green "APACE · simulation", amber "APACE · not in simulation" (runs are refused),
		// grey "not connected", striped "SIMULATOR". A click opens the APACE section. It looks at APACE every few
		// seconds by itself, so it is right without a card on screen. True when clicked.
		bool DrawStatusChip(const RedSquirrelTheme& theme);
		void SetOpenSection(std::function<void()> open) { openSection = std::move(open); }
		// The state as text, for click scripts: "apace_link_ready=1 ...".
		Json StateJson() const;
		void Shutdown();
		// The simulator of a click script listens on its own port: the link talks to that one from now on.
		void UsePort(int port);
		// What a Link run went against, for its report: APACE or SIMULATOR, the port and the workspace.
		std::string TargetText() const;
		// For the click scripts: the failed step last shown on the canvas, spaces as underscores.
		void NoteRevealedStep(std::string step) { for (char& letter : step) if (letter == ' ') letter = '_'; lastRevealedStep = step; }
		int Port() const { return linkPort.load(); }
		// An integration run talks to APACE on the link's connection and watches its own process meanwhile, so a run
		// card gets no node rows: the card says so instead of looking empty. Called from the run's task.
		static void IntegrationRunStarted() { ++integrationRuns; }
		static void IntegrationRunEnded() { --integrationRuns; }
		static bool IntegrationRunGoes() { return (integrationRuns.load() > 0); }

	private:
		GUI_RedSquirrelApaceLink();
		static inline std::atomic<int> integrationRuns{ 0 };
		void StopService();
		enum class ConnectPhase { Hidden, Ask, Connecting, Connected, Failed };
		void OpenConnect(ConnectPhase phase);
		ConnectPhase connectPhase = ConnectPhase::Hidden;
		double connectSince = 0.0;       // when the phase began (ImGui time)
		int connectDrawnFrame = -1;
		bool connectFocus = false;       // bring the window to the front once, when it opens
		void DrawStateChips(const RedSquirrelTheme& theme, const ApaceLinkSnapshot& snapshot) const;

		std::shared_ptr<ApaceRunner> runner = std::make_shared<ApaceRunner>();
		std::unique_ptr<ApaceLinkService> service;
		UiTokenSource redraw;
		std::atomic<int> linkPort{ kApaceDefaultPort };
		std::string selectedOnPage;
		// What one run card in the chat holds. Each card keeps its own run and its own node states: only the live card (the
		// newest one, or the one whose Run was pressed last) takes new snapshots; the others show what they last had.
		struct CardState
		{
			bool seen = false;
			std::string picked;            // the process, once the person picked one of several
			std::string wanted;            // what the card runs: picked, else what was asked
			bool hasReport = false;
			ApaceRunReport report;         // this card's own chain, copied while it is the card that asked for it
			ApaceProcessDetail nodes;      // the node states last shown; replaced only by a complete newer snapshot
			bool awaitingEnd = false;      // its Run was pressed and its process is not over yet
			std::shared_ptr<const ApaceRunReport> reportBefore;   // the chain report that was there when Run was pressed: not this run's
			bool finished = false;         // its run is over: the node states are frozen as they ended
			bool confirmAbort = false;     // Abort was pressed: the card asks before it sends it
			bool queued = false;           // Run was pressed while another card's process runs: it waits its turn
			std::string queuedBehind;      // the process it waits for
			bool stopped = false;          // Stop or Abort ended this run
			double startedAt = 0.0;        // when Run started it (ImGui time)
			double endedAt = 0.0;          // when it was over; 0 while it runs
			bool showReport = false;       // the body shows the run report instead of the nodes
			std::vector<ApaceLogLine> reportLog;   // the last lines of APACE's log when the run ended in an error
			std::string note;              // why Run did not start anything ("APACE is busy with X")
			int phase = 0;                 // CardPhase as last drawn, for the scripts
			int drawnFrame = -1;
			double overSince = 0.0;        // when its process was first seen over while the card was not drawn
		};
		// The one state a card is in. Each has its label and its own buttons.
		enum class CardPhase { Ready, Queued, Checking, Running, Paused, Done, Failed, Stopped };
		static const char* CardPhaseName(CardPhase phase);
		// The APACE place.
		static constexpr std::size_t kPlaceCardBase = 1000000;   // the place's own cards; the chat's cards count from 0
		std::vector<std::pair<std::size_t, std::string>> placeCards;   // the cards the place shows: index and what was asked
		std::size_t placeCardsMade = 0;
		bool drawingPlace = false;
		int drawingPlaceFrame = -1;        // the frame the place was last drawn in: its small windows go in front of it
		std::function<void()> openPlace;
		std::function<void()> openReports;
		char placeCommand[256] = {};
		char placeSearch[96] = {};
		char placeLogSearch[96] = {};
		bool logInfo = true;
		bool logWarn = true;
		bool logError = true;
		bool logStickToEnd = true;
		std::size_t logShownCount = 0;
		std::string placeNote;
		std::vector<std::string> homeChoices;      // several homing processes: the person picks
		std::size_t placeCheckAsked = 0;           // how many names the graph checks were last asked for
		bool placeShownOnce = false;
		void OpenCardFor(const std::string& process, bool start);
		void StartHome();
		int PlaceIconState(const ApaceLinkSnapshot& snapshot) const;   // 0 default, 1 simulation, 2 run, 3 error
		void DrawPlaceProcesses(const RedSquirrelTheme& theme, const ApaceLinkSnapshot& snapshot);
		void DrawPlaceSide(const RedSquirrelTheme& theme, const ApaceLinkSnapshot& snapshot);
		// Where a clean close or restart stands, with Save / Discard / Cancel when APACE has unsaved changes.
		void DrawCloseState(const RedSquirrelTheme& theme);
		std::deque<std::size_t> runQueue;  // the cards that wait for the running one, in the order Run was pressed
		int cardsUpdatedFrame = -1;
		void StartOrQueue(std::size_t index, const std::string& process);
		void StartCard(std::size_t index, const std::string& process);
		void EndRunAsStopped(CardState& card);
		void FinishCard(CardState& card, const std::string& process, const ApaceLinkSnapshot& snapshot, bool failed);
		void UpdateCards();                // once a frame: ends the runs of cards that are not on screen, starts the next queued one
		void DrawCardReport(const RedSquirrelTheme& theme, const CardState& card, const std::string& process, float height) const;
		std::map<std::size_t, CardState> cards;
		std::size_t liveCard = 0;
		bool hasLiveCard = false;
		std::size_t runCard = 0;           // the card whose Run started the last chain
		bool hasRunCard = false;
		std::string lastAutoReset;         // the process the link reset by itself after its own run ended
		std::function<void()> openSection; // opens Settings > Run APACE, where the APACE section is
		double lastGlance = -100.0;        // when the status chip last asked for the state (ImGui time)
		void ConfigureInBackground();
		std::string CatalogLabel(const ApaceProcessCatalog& catalog) const;
		bool suggestHovered = false;       // the suggestion list was under the mouse last frame: it stays for the click
		int suggestShown = 0;              // how many names the list showed last (state for scripts)
		std::string lastDidYouMean;        // the names the last "did you mean" offered
		mutable std::mutex targetMutex;
		std::string targetWorkspace;       // the workspace setting as last read in the background
		std::string lastCardStop;          // stop or abort: what a run card last sent
		// Stop (or, after the confirm, Abort) from a run card: the process pauses and every axis gets the command.
		void StopFromCard(const std::string& process, bool abort, const ApaceLinkSnapshot& snapshot);
		std::string lastRevealedStep;      // the failed step of a Link run last shown on the canvas
		std::string lastProcessProperty;   // the Process property last drawn in the Integration inspector
		void MarkRunCard(std::size_t index);
		std::shared_ptr<std::mutex> chosenMutex = std::make_shared<std::mutex>();
		std::shared_ptr<ApaceRunner::ProgramChoice> chosen = std::make_shared<ApaceRunner::ProgramChoice>();
	};
}

#endif

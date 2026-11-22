#pragma once

// The APACE link in the app: the process and node panel, the "run the process" card in Ask and the APACE page.
// Everything here exists only in a build with REDSQUIRREL_WITH_APACE_LINK; the offline build compiles none of it.
#ifdef REDSQUIRREL_WITH_APACE_LINK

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
		// The APACE page: connection, axes, processes and nodes, command log.
		void DrawPage(const RedSquirrelTheme& theme);
		// The small window that connects to APACE: asks (from the Start button), shows the squirrel reaching APACE while
		// it starts and answers, a short happy moment when connected, then closes by itself. Drawn once per frame.
		void DrawConnectWindow(const RedSquirrelTheme& theme);

		// Reads the Settings, finds the program off the UI thread, then hands the request to the service.
		void Ask(std::function<void(ApaceLinkService&)> request);
		// The action apace.run: the newest card for that process, when there is one, becomes the card of this run.
		void RunProcess(const std::string& process);
		// The state as text, for click scripts: "apace_link_ready=1 ...".
		Json StateJson() const;
		void Shutdown();
		// The simulator of a click script listens on its own port: the link talks to that one from now on.
		void UsePort(int port);
		int Port() const { return linkPort.load(); }

	private:
		GUI_RedSquirrelApaceLink();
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
		};
		std::map<std::size_t, CardState> cards;
		std::size_t liveCard = 0;
		bool hasLiveCard = false;
		std::size_t runCard = 0;           // the card whose Run started the last chain
		bool hasRunCard = false;
		std::string lastAutoReset;         // the process the link reset by itself after its own run ended
		void MarkRunCard(std::size_t index);
		std::shared_ptr<std::mutex> chosenMutex = std::make_shared<std::mutex>();
		std::shared_ptr<ApaceRunner::ProgramChoice> chosen = std::make_shared<ApaceRunner::ProgramChoice>();
	};
}

#endif

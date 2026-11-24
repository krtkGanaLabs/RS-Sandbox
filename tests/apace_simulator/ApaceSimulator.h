#pragma once

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelApaceSocket.h"

namespace redsquirrel
{
	// A stand-in for APACE's remote control, for tests and demos of the APACE link: "SIMULATOR, not APACE".
	// It holds no APACE code; it answers the protocol's verbs from made-up processes whose nodes finish on a timer.
	// Safe from any thread: a listener answers, a window reads Look() and flips the switches.
	class ApaceSimulator
	{
	public:
		struct Switches
		{
			bool simulation = true;
			bool loggedIn = true;
			bool licenceValid = true;
			bool resourceOnHardware = false;
			bool newVerbs = true;        // off: answers like an older APACE, "err unknown verb"
			bool answerSlowly = false;   // the listener waits before each answer
			bool stalled = false;        // answers like an APACE whose window is held by a dialog: "err pump stalled ..."
			bool leaveActive = false;    // a finished process keeps its execution active until a reset, and the list says so
			bool pageVerbs = true;       // off: an APACE without app.info, process.check, log.tail, sim.state, app.dirty, app.close, sim.off
			bool dirty = false;          // a module with unsaved changes (ProcessManager), as after an edit in APACE
			bool axisMoving = false;     // an axis is not at standstill: sim.off is refused
			bool saveFails = false;      // "app.close save" cannot save: APACE says so and stays open
			bool closeGate = false;      // an older APACE: app.close is refused while global simulation is off
		};

		struct SimulatedNode
		{
			std::string id;
			std::string name;
			std::string type;
			std::string state = "State_Idle";
			std::string error;
		};

		struct SimulatedProcess
		{
			std::string name;
			std::string state = "State_Idle";   // State_Idle, State_Running, State_Paused, State_Done, State_Error
			std::vector<SimulatedNode> nodes;
			int failingNode = -1;               // index of the node that fails, -1 for none
			std::string failText;
			int current = -1;                   // the node that runs or stopped, -1 before a start
			bool leftActive = false;            // Done, but its execution is still held until a reset
			std::chrono::milliseconds intoNode{ 0 };
		};

		struct View
		{
			Switches switches;
			std::vector<SimulatedProcess> processes;
			std::vector<std::string> requests;   // the last requests received, oldest first
			unsigned long long revision = 0;
		};

		static constexpr const char* kTitle = "SIMULATOR, not APACE";
		static constexpr std::size_t kRequestsKept = 200;

		explicit ApaceSimulator(std::chrono::milliseconds timePerNode = std::chrono::seconds(4));

		// One request line in, the reply text out (without the end marker).
		std::string Answer(const std::string& line);
		// Lets the running nodes get older; the listener calls it with real time, a test with any time.
		void Advance(std::chrono::milliseconds elapsed);

		void SetSwitches(const Switches& switches);
		bool AdvanceOneNode(const std::string& process);     // the window's buttons
		bool FailCurrentNode(const std::string& process);
		void RequestExit();
		bool ExitRequested() const;
		std::chrono::milliseconds AnswerDelay() const;
		View Look() const;

	private:
		SimulatedProcess* Find(const std::string& name);
		std::string RunRefusal() const;                        // empty when a run or reset may happen
		bool AnyRunning() const;
		void Start(SimulatedProcess& process);
		void Reset(SimulatedProcess& process);
		void FinishCurrentNode(SimulatedProcess& process, bool failed, const std::string& failText);
		std::string AppState() const;
		std::string ProcessList() const;
		std::string ProcessState(const SimulatedProcess& process, const std::string& filter) const;

		mutable std::mutex mutex;
		std::chrono::milliseconds perNode;
		Switches switches;
		std::vector<SimulatedProcess> processes;
		std::vector<std::string> requests;
		bool exitRequested = false;
		bool simulationSwitchedOn = false;   // sim.on changed it: McPar counts as unsaved until sim.off puts it back
		bool quitWaits = false;              // quit arrived with unsaved changes: "the dialog is open" until they are gone
		struct LogEntry
		{
			unsigned long long id = 0;
			std::string time;
			std::string level;
			std::string text;
		};
		std::vector<LogEntry> logLines;
		unsigned long long nextLogId = 1;
		void AddLog(const char* level, const std::string& text);
		std::vector<std::string> DirtyModules() const;
		std::string PageAnswer(const std::vector<std::string>& words);   // the page's messages; empty: not one of them
		std::string WriteGate() const;   // the refusal of a message that changes something, in APACE's order; empty when it may go
		bool AnyExecuting() const;       // running, paused or stopped on an error: an execution is active
		bool dryRun = false;             // the one global bool switch param.get and param.set know: Global DryRun
		std::string selected = "DemoRun";   // the process open in the editor
		unsigned long long revision = 0;
	};

	// Listens on 127.0.0.1 and serves one simulator: line in, reply and end marker out. Its thread also moves time.
	class ApaceSimulatorServer
	{
	public:
		explicit ApaceSimulatorServer(ApaceSimulator& simulatorToServe) : simulator(simulatorToServe) {}
		~ApaceSimulatorServer();
		ApaceSimulatorServer(const ApaceSimulatorServer&) = delete;
		ApaceSimulatorServer& operator=(const ApaceSimulatorServer&) = delete;

		// port 0 picks a free one. False with the reason when the port cannot be listened on.
		bool Start(int port, std::string& error);
		void Stop();
		int Port() const { return listeningPort; }

	private:
		void Serve();

		ApaceSimulator& simulator;
		apacesocket::Handle listener = apacesocket::kNoHandle;
		int listeningPort = 0;
		std::atomic<bool> stopRequested{ false };
		std::thread worker;
	};
}

#include "ApaceSimulator.h"

#include <algorithm>
#include <ctime>
#include <sstream>

#include "RedSquirrelApaceTransport.h"

namespace redsquirrel
{
	namespace
	{
		ApaceSimulator::SimulatedProcess MakeProcess(const std::string& name, const std::vector<std::string>& nodeNames, int failingNode,
			const std::string& failText)
		{
			ApaceSimulator::SimulatedProcess process;
			process.name = name;
			process.failingNode = failingNode;
			process.failText = failText;
			int number = 0;
			for (const std::string& nodeName : nodeNames)
			{
				ApaceSimulator::SimulatedNode node;
				node.id = std::to_string(100 + (++number));
				node.name = nodeName;
				node.type = (nodeName.rfind("Move", 0) == 0) ? "NodeAxisMove" : (nodeName.rfind("Wait", 0) == 0) ? "NodeWait" : "NodeStep";
				process.nodes.push_back(node);
			}
			return process;
		}

		std::vector<std::string> Words(const std::string& line)
		{
			std::vector<std::string> words;
			std::istringstream stream(line);
			for (std::string word; stream >> word;)
				words.push_back(word);
			return words;
		}

		// The state text as APACE prints it: a paused process is "State_Ready exec=active,paused".
		std::string StateText(const ApaceSimulator::SimulatedProcess& process)
		{
			const int errors = static_cast<int>(std::count_if(process.nodes.begin(), process.nodes.end(),
				[](const ApaceSimulator::SimulatedNode& node) { return node.state == "State_Error"; }));
			const std::string& state = process.state;
			const std::string shown = (state == "State_Paused") ? "State_Ready" : state;
			const char* exec = (state == "State_Running") ? "active,running" : (state == "State_Paused") ? "active,paused"
				: (state == "State_Error" || (state == "State_Done" && process.leftActive)) ? "active" : "-";
			return (shown + " exec=" + exec + " err=" + std::to_string(errors));
		}

		std::string DashIfEmpty(const std::string& text)
		{
			return (text.empty() ? std::string("-") : text);
		}
	}

	ApaceSimulator::ApaceSimulator(std::chrono::milliseconds timePerNode) : perNode(timePerNode)
	{
		const std::string outOfRange = "target 480.0 is outside the travel range 0 to 300";
		processes.push_back(MakeProcess("DemoRun", { "Start", "MoveToPick", "WaitSettle", "MoveToPlace", "Finish" }, -1, ""));
		processes.push_back(MakeProcess("DemoFail", { "Start", "MoveToPick", "MoveToPlace", "WaitSettle", "Finish" }, 2, outOfRange));
		// For suites run through the link: three that pass and one that fails at its second node.
		for (const char* name : { "SuitePassA", "SuitePassB", "SuitePassC" })
			processes.push_back(MakeProcess(name, { "Start", "WaitSettle", "Finish" }, -1, ""));
		processes.push_back(MakeProcess("SuiteFailB", { "Start", "WaitVacuum", "Finish" }, 1, "vacuum was not reached within 500 ms"));
		// A few more names, some with an underscore in front as real processes have, for the name suggestions.
		for (const char* name : { "_Homing", "_TableCalibration", "PickAndPlace" })
			processes.push_back(MakeProcess(name, { "Start", "MoveToPick", "Finish" }, -1, ""));
	}

	ApaceSimulator::SimulatedProcess* ApaceSimulator::Find(const std::string& name)
	{
		for (SimulatedProcess& process : processes)
			if (process.name == name)
				return &process;
		return nullptr;
	}

	bool ApaceSimulator::AnyRunning() const
	{
		return std::any_of(processes.begin(), processes.end(), [](const SimulatedProcess& process) { return process.state == "State_Running"; });
	}

	std::string ApaceSimulator::RunRefusal() const
	{
		if (!switches.loggedIn)
			return "err refused no active session";
		if (!switches.simulation)
			return "err refused global simulation is off";
		if (switches.resourceOnHardware)
			return "err refused resource not simulated: axis/AxisZ";
		if (!switches.licenceValid)
			return "err refused licence invalid and demo expired";
		return {};
	}

	void ApaceSimulator::Reset(SimulatedProcess& process)
	{
		process.state = "State_Idle";
		process.current = -1;
		process.leftActive = false;
		process.intoNode = std::chrono::milliseconds(0);
		for (SimulatedNode& node : process.nodes)
		{
			node.state = "State_Idle";
			node.error.clear();
		}
	}

	void ApaceSimulator::Start(SimulatedProcess& process)
	{
		Reset(process);
		AddLog("INFO", "process " + process.name + " started");
		process.state = "State_Running";
		process.current = 0;
		process.nodes.front().state = "State_Running";
	}

	void ApaceSimulator::FinishCurrentNode(SimulatedProcess& process, bool failed, const std::string& failText)
	{
		if (process.current < 0 || process.current >= static_cast<int>(process.nodes.size()))
			return;
		SimulatedNode& node = process.nodes[static_cast<std::size_t>(process.current)];
		process.intoNode = std::chrono::milliseconds(0);
		if (failed)
		{
			node.state = "State_Error";
			node.error = failText;
			AddLog("ERROR", process.name + ": node " + node.name + ": " + failText);
			process.state = "State_Error";   // stays on the node: paused with an error
			return;
		}
		node.state = "State_Done";
		node.error.clear();
		AddLog("INFO", process.name + ": node " + node.name + " done");
		if (process.current + 1 == static_cast<int>(process.nodes.size()))
		{
			AddLog("INFO", "process " + process.name + " finished");
			process.state = "State_Done";
			process.leftActive = switches.leaveActive;
			return;
		}
		++process.current;
		process.nodes[static_cast<std::size_t>(process.current)].state = "State_Running";
	}

	void ApaceSimulator::Advance(std::chrono::milliseconds elapsed)
	{
		std::lock_guard<std::mutex> lock(mutex);
		bool changed = false;
		for (SimulatedProcess& process : processes)
		{
			if (process.state != "State_Running")
				continue;
			process.intoNode += elapsed;
			while (process.state == "State_Running" && process.intoNode >= perNode)
			{
				const std::chrono::milliseconds rest = process.intoNode - perNode;
				FinishCurrentNode(process, process.current == process.failingNode, process.failText);
				process.intoNode = (process.state == "State_Running") ? rest : std::chrono::milliseconds(0);
				changed = true;
			}
		}
		if (changed)
			++revision;
	}

	void ApaceSimulator::AddLog(const char* level, const std::string& text)
	{
		const std::time_t now = std::time(nullptr);
		std::tm parts{};
#ifdef _WIN32
		localtime_s(&parts, &now);
#else
		localtime_r(&now, &parts);
#endif
		char time[16];
		std::strftime(time, sizeof(time), "%H:%M:%S", &parts);
		logLines.push_back({ nextLogId++, time, level, text });
		if (logLines.size() > 1000)
			logLines.erase(logLines.begin());
	}

	std::vector<std::string> ApaceSimulator::DirtyModules() const
	{
		std::vector<std::string> modules;
		if (switches.dirty)
			modules.push_back("ProcessManager");
		if (simulationSwitchedOn)
			modules.push_back("McPar");
		return modules;
	}

	// The messages of the APACE page and of a clean close, in the shapes docs/apace/RemoteControlMessages.md gives.
	std::string ApaceSimulator::PageAnswer(const std::vector<std::string>& words)
	{
		const std::string& verb = words[0];
		const bool mine = verb == "app.info" || verb == "process.check" || verb == "log.tail" || verb == "sim.state" || verb == "app.dirty"
			|| verb == "app.close" || verb == "sim.off" || verb == "axes.state" || verb == "process.groups";
		if (!mine)
			return {};
		if (!switches.pageVerbs)
			return "err unknown verb";
		if (verb == "app.info")
			return std::string("ok\nversion=simulator 1.0\nuser=") + (switches.loggedIn ? "simulator" : "-") + "\nlicence=" + (switches.licenceValid ? "licensed" : "expired")
				+ "\nmachine=Idle";
		if (verb == "sim.state")
			return std::string("ok simulation=") + (switches.simulation ? "on" : "off");
		if (verb == "axes.state")
			return "ok\nAxisX\tpower=1\tpos=12.500\thomed=1\tstate=Idle\nAxisY\tpower=1\tpos=0.000\thomed=1\tstate=Idle\nAxisZ\tpower=1\tpos=-3.250\thomed=0\tstate=Idle";
		if (verb == "process.groups")
		{
			std::string text = "ok";
			for (const SimulatedProcess& process : processes)
				text += std::string("\n") + (process.name.rfind("_", 0) == 0 ? "Global" : "Definition") + "\t" + process.name;
			return text;
		}
		if (verb == "process.check")
		{
			if (words.size() < 2 || Find(words[1]) == nullptr)
				return "err no such process";
			if (words[1] == "PickAndPlace")
				return "ok PickAndPlace\tproblems=3\ndangling\tMoveToPark\ndangling\tWaitGripper\ndeadend\tCheckVacuum";
			return "ok " + words[1] + "\tproblems=0";
		}
		if (verb == "log.tail")
		{
			const unsigned long long after = words.size() > 1 ? std::strtoull(words[1].c_str(), nullptr, 10) : 0;
			const std::size_t most = words.size() > 2 ? static_cast<std::size_t>(std::atoi(words[2].c_str())) : 100;
			std::string text = "ok last=" + std::to_string(nextLogId - 1);
			std::size_t given = 0;
			for (const LogEntry& entry : logLines)
				if (entry.id > after && given < most)
				{
					text += "\n" + std::to_string(entry.id) + "\t" + entry.time + "\t" + entry.level + "\t" + entry.text;
					++given;
				}
			return text;
		}
		if (verb == "app.dirty")
		{
			const std::vector<std::string> modules = DirtyModules();
			std::string text = "ok modules=" + std::to_string(modules.size());
			for (const std::string& module : modules)
				text += "\n" + module;
			return text;
		}
		if (verb == "sim.off")
		{
			if (AnyRunning())
				return "err refused execution active";
			if (!switches.simulation)
				return "ok already-off";
			switches.simulation = false;
			simulationSwitchedOn = false;
			AddLog("INFO", "global simulation switched off");
			return "ok sim.off";
		}
		// app.close save | discard
		if (words.size() < 2 || (words[1] != "save" && words[1] != "discard"))
			return "err need: app.close save|discard";
		if (AnyRunning())
			return "err refused running";
		if (!switches.simulation)
			return "err refused simulation-off";
		AddLog("INFO", "closing, unsaved changes " + std::string(words[1] == "save" ? "saved" : "discarded"));
		exitRequested = true;
		return "ok closing";
	}

	std::string ApaceSimulator::AppState() const
	{
		std::string running;
		std::string executing;
		for (const SimulatedProcess& process : processes)
		{
			if (process.state == "State_Running")
				running += (running.empty() ? "" : ",") + process.name;
			if (process.state == "State_Running" || process.state == "State_Paused" || process.state == "State_Error")
				executing += (executing.empty() ? "" : ",") + process.name;
		}
		// Like APACE: with global simulation off every resource without a flag of its own counts as on hardware.
		const bool allOnHardware = !switches.simulation;
		const int onHardware = allOnHardware ? 6 : (switches.resourceOnHardware ? 1 : 0);
		const char* otherAxes = allOnHardware ? "hw" : "sim";
		std::ostringstream text;
		text << "ok\nlogin=" << (switches.loggedIn ? 1 : 0) << "\nuser=" << (switches.loggedIn ? "simulator" : "-")
			<< "\nsim=" << (switches.simulation ? 1 : 0)
			<< "\nresourcesSim=" << (6 - onHardware) << "\nresourcesHw=" << onHardware
			<< "\nhw=" << (allOnHardware ? "AxisX,AxisY,AxisZ,Valve1,Valve2,Camera" : switches.resourceOnHardware ? "AxisZ" : "-")
			<< "\naxes=AxisX:" << otherAxes << ",AxisY:" << otherAxes << ",AxisZ:" << (onHardware > 0 ? "hw" : "sim")
			<< "\nlicence=" << (switches.licenceValid ? "licensed" : "expired")
			<< "\nexecActive=" << DashIfEmpty(executing) << "\nrunning=" << DashIfEmpty(running);
		return text.str();
	}

	std::string ApaceSimulator::ProcessList() const
	{
		std::string text;   // like APACE: rows only, no "ok" line
		for (const SimulatedProcess& process : processes)
			text += (text.empty() ? "" : "\n") + process.name + "\t" + StateText(process) + (process.name == "DemoRun" ? "\t<open>" : "");
		// Like APACE: a note after the rows while an execution that is over is still held.
		std::string held;
		for (const SimulatedProcess& process : processes)
			if (process.leftActive)
				held += (held.empty() ? "" : ", ") + process.name;
		if (!held.empty())
			text += "\n(execution active in: " + held + " - this blocks closing the app and editing graphs; clear it with \"process.reset\")";
		return (text.empty() ? std::string("(none)") : text);
	}

	std::string ApaceSimulator::ProcessState(const SimulatedProcess& process, const std::string& filter) const
	{
		std::string rows;
		int shown = 0;
		for (const SimulatedNode& node : process.nodes)
		{
			if (!filter.empty() && node.name.find(filter) == std::string::npos)
				continue;
			++shown;
			rows += "\n" + process.name + "\t" + node.id + "\t" + node.name + "\t" + node.type + "\t" + node.state + "\t0\t"
				+ DashIfEmpty(process.state == "State_Running" ? std::string() : node.error);   // error text only while nothing runs
		}
		return "ok " + process.name + "\t" + StateText(process) + "\tautostart=0\tstandalone=1\tresettable=" + (process.state == "State_Running" ? "0" : "1")
			+ "\tnodes=" + std::to_string(shown) + rows;
	}

	std::string ApaceSimulator::Answer(const std::string& line)
	{
		std::lock_guard<std::mutex> lock(mutex);
		requests.push_back(line.substr(0, 200));
		if (requests.size() > kRequestsKept)
			requests.erase(requests.begin());
		++revision;

		const std::vector<std::string> words = Words(line);
		if (words.empty())
			return "err empty";
		const std::string& verb = words[0];
		const std::string name = (words.size() > 1) ? words[1] : std::string();
		const bool isNewVerb = verb == "app.state" || verb == "process.state" || verb == "sim.on" || verb == "process.run" || verb == "process.step"
			|| verb == "process.resetall";
		if (isNewVerb && !switches.newVerbs)
			return "err unknown verb";

		if (verb == "ping")
			return "pong";
		if (verb == "simulator.set")
		{
			// Not an APACE verb: lets a click script flip what the simulator reports. simulator.set <switch> <0|1>
			const bool on = (words.size() > 2 && words[2] == "1");
			if (name == "simulation") switches.simulation = on;
			else if (name == "login") switches.loggedIn = on;
			else if (name == "licence") switches.licenceValid = on;
			else if (name == "hardware") switches.resourceOnHardware = on;
			else if (name == "newverbs") switches.newVerbs = on;
			else if (name == "slow") switches.answerSlowly = on;
			else if (name == "stalled") switches.stalled = on;
			else if (name == "leaveactive") switches.leaveActive = on;
			else if (name == "pageverbs") switches.pageVerbs = on;
			else if (name == "dirty") switches.dirty = on;
			else return "err simulator.set <simulation|login|licence|hardware|newverbs|slow|stalled|leaveactive|pageverbs|dirty> <0|1>";
			if (quitWaits && DirtyModules().empty())
				exitRequested = true;   // the person answered the dialog: the quit that waited goes through
			return "ok " + name + "=" + (on ? "1" : "0");
		}
		if (switches.stalled)
			return "err pump stalled: no imgui frame for 3000 ms";   // every verb but ping, as when a dialog holds APACE's window
		if (verb == "help")
			return "ok ping help process.list app.state process.state sim.on process.run process.pause process.continue process.step process.reset process.resetall axes.list axes.cmd quit";
		if (verb == "process.list")
			return ProcessList();
		if (verb == "app.state")
			return AppState();
		if (const std::string page = PageAnswer(words); !page.empty())
			return page;
		if (verb == "axes.list")   // as APACE has it: name, type, sim|hw, state, encoder position, target position
			return "AxisX\tLinear\tsim\tIdle\t12.500\t12.500\nAxisY\tLinear\tsim\tIdle\t0.000\t0.000\nAxisZ\tLinear\t"
				+ std::string(switches.resourceOnHardware ? "hw" : "sim") + "\tIdle\t-3.250\t-3.250";
		if (verb == "graph.problems")   // an older message: free text, one line per problem, for all graphs together
			return "PickAndPlace: node MoveToPark has no connection at its output\nPickAndPlace: node WaitGripper has no connection at its output\n"
				"PickAndPlace: node CheckVacuum is a dead end";
		if (verb == "axes.cmd")
			return (words.size() >= 3 && (words[2] == "Stop" || words[2] == "Abort" || words[2] == "Atop" || words[2] == "PwrOn" || words[2] == "PwrOff")) ? "ok" : "err unknown axis command";
		if (verb == "quit")
		{
			if (AnyRunning() || !switches.loggedIn)
				return "ok";   // like APACE: accepted, then silently not done
			if (!DirtyModules().empty())
			{
				quitWaits = true;   // like APACE: its Unsaved Changes dialog is open and waits for a click
				return "ok";
			}
			exitRequested = true;
			return "ok";
		}
		if (verb == "sim.on")
		{
			if (!switches.loggedIn)
				return "err refused no active session";
			if (AnyRunning())
				return "err refused execution active";
			if (switches.simulation)
				return "ok already-on";
			switches.simulation = true;
			simulationSwitchedOn = true;
			AddLog("WARN", "global simulation switched on; homing is invalidated on AxisX, AxisY, AxisZ");
			return "ok sim.on\nsimulation=on\nwas=off\nhomingInvalidated=AxisX,AxisY,AxisZ\nnote=homing is invalidated on those axes; home them again before moving\nresourceFlags=unchanged\nsaved=no";
		}
		if (verb == "process.resetall")
		{
			const std::string refusal = RunRefusal();
			if (!refusal.empty())
				return refusal;
			int queued = 0;
			int idle = 0;
			int refused = 0;
			std::string rows;
			for (SimulatedProcess& process : processes)
			{
				int& count = (process.state == "State_Running") ? refused : (process.state == "State_Idle") ? idle : queued;
				++count;
				rows += "\n" + process.name + "\t" + ((&count == &refused) ? "refused-running" : (&count == &idle) ? "idle" : "queued");
				if (&count != &refused)
					Reset(process);
			}
			return "ok queued=" + std::to_string(queued) + "\tidle=" + std::to_string(idle) + "\trefused=" + std::to_string(refused) + rows;
		}

		const bool isProcessVerb = verb == "process.state" || verb == "process.run" || verb == "process.start" || verb == "process.pause"
			|| verb == "process.continue" || verb == "process.step" || verb == "process.reset";
		if (!isProcessVerb)
			return "err unknown verb";
		SimulatedProcess* process = Find(name);
		if (process == nullptr)
			return (verb == "process.state") ? "err no process \"" + name + "\"; have: DemoRun DemoFail" : "err refused no such process: " + name;
		if (verb == "process.state")
			return ProcessState(*process, (words.size() > 2) ? words[2] : std::string());
		if (verb == "process.pause")
		{
			if (process->state != "State_Running")
				return "err refused not running";
			process->state = "State_Paused";
			return "ok paused " + process->name + ": " + StateText(*process);
		}
		if (verb == "process.start")
		{
			if (RunRefusal().empty() && process->state != "State_Running")
				Start(*process);
			return "ok started";   // like APACE: says so even when nothing started
		}

		const std::string refusal = RunRefusal();
		if (!refusal.empty())
			return refusal;
		if (verb == "process.run")
		{
			if (process->state == "State_Running" || process->state == "State_Paused")
				return "err refused execution already active: " + process->name;
			const std::string before = StateText(*process);   // like APACE: the text is read before the start ran
			Start(*process);
			return "ok accepted " + process->name + "\t" + before;
		}
		if (verb == "process.continue")
		{
			if (process->state != "State_Paused")
				return "err refused not paused";
			process->state = "State_Running";
			return "ok continued " + process->name + ": " + StateText(*process);
		}
		if (verb == "process.reset")
		{
			if (process->state == "State_Running")
				return "err refused running";
			Reset(*process);
			return "ok reset " + process->name;
		}
		// process.step <name> [ready|error|<node>...] [nobreak]
		if (process->current < 0)
			return "err refused not started: use process.run";
		if (process->state != "State_Paused" && process->state != "State_Error")
			return "err refused pause first";
		const bool redoFailed = std::find(words.begin() + 2, words.end(), "error") != words.end();
		if (process->state == "State_Error")
		{
			if (!redoFailed)
				return "ok stepped=0\tprocess=" + process->name + "\tmode=ready\tnobreak=0";   // nothing is Ready: the failed node needs "error"
			process->state = "State_Paused";
		}
		FinishCurrentNode(*process, process->current == process->failingNode, process->failText);
		return "ok stepped=1\tprocess=" + process->name + "\tmode=" + (redoFailed ? "error" : "ready") + "\tnobreak=0\nnote=asynchronous; read the result with process.state " + process->name;
	}

	void ApaceSimulator::SetSwitches(const Switches& newSwitches)
	{
		std::lock_guard<std::mutex> lock(mutex);
		switches = newSwitches;
		++revision;
	}

	bool ApaceSimulator::AdvanceOneNode(const std::string& name)
	{
		std::lock_guard<std::mutex> lock(mutex);
		SimulatedProcess* process = Find(name);
		if (process == nullptr || process->state != "State_Running")
			return false;
		FinishCurrentNode(*process, false, "");
		++revision;
		return true;
	}

	bool ApaceSimulator::FailCurrentNode(const std::string& name)
	{
		std::lock_guard<std::mutex> lock(mutex);
		SimulatedProcess* process = Find(name);
		if (process == nullptr || process->state != "State_Running")
			return false;
		FinishCurrentNode(*process, true, "failed by hand in the simulator");
		++revision;
		return true;
	}

	void ApaceSimulator::RequestExit()
	{
		std::lock_guard<std::mutex> lock(mutex);
		exitRequested = true;
	}

	bool ApaceSimulator::ExitRequested() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return exitRequested;
	}

	std::chrono::milliseconds ApaceSimulator::AnswerDelay() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return std::chrono::milliseconds(switches.answerSlowly ? 1500 : 0);
	}

	ApaceSimulator::View ApaceSimulator::Look() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		View view;
		view.switches = switches;
		view.processes = processes;
		view.requests = requests;
		view.revision = revision;
		return view;
	}

	ApaceSimulatorServer::~ApaceSimulatorServer()
	{
		Stop();
	}

	bool ApaceSimulatorServer::Start(int port, std::string& error)
	{
		if (worker.joinable())
		{
			error = "already listening";
			return false;
		}
		listeningPort = port;
		listener = apacesocket::ListenLoopback(listeningPort, error);
		if (listener == apacesocket::kNoHandle)
			return false;
		stopRequested = false;
		worker = std::thread([this] { Serve(); });
		return true;
	}

	void ApaceSimulatorServer::Stop()
	{
		stopRequested = true;
		if (worker.joinable())
			worker.join();
		apacesocket::CloseHandle(listener);
		listener = apacesocket::kNoHandle;
	}

	void ApaceSimulatorServer::Serve()
	{
		using namespace std::chrono_literals;
		struct Client
		{
			apacesocket::Handle handle;
			std::string received;
		};
		std::vector<Client> clients;
		apacesocket::Clock::time_point last = apacesocket::Clock::now();
		while (!stopRequested)
		{
			const apacesocket::Clock::time_point now = apacesocket::Clock::now();
			simulator.Advance(std::chrono::duration_cast<std::chrono::milliseconds>(now - last));
			last = now;

			const apacesocket::Handle accepted = apacesocket::AcceptOne(listener, clients.empty() ? 20ms : 1ms);
			if (accepted != apacesocket::kNoHandle)
				clients.push_back({ accepted, {} });
			for (std::size_t index = 0; index < clients.size();)
			{
				Client& client = clients[index];
				const apacesocket::Received state = apacesocket::ReceiveSome(client.handle, client.received, 5ms);
				bool keep = (state == apacesocket::Received::Data || state == apacesocket::Received::Timeout) && client.received.size() <= kApaceLineLimit;
				for (std::size_t lineEnd = client.received.find('\n'); keep && lineEnd != std::string::npos; lineEnd = client.received.find('\n'))
				{
					std::string line = client.received.substr(0, lineEnd);
					client.received.erase(0, lineEnd + 1);
					if (!line.empty() && line.back() == '\r')
						line.pop_back();
					const std::chrono::milliseconds delay = simulator.AnswerDelay();
					if (delay.count() > 0)
						std::this_thread::sleep_for(delay);
					std::string error;
					keep = apacesocket::SendAll(client.handle, simulator.Answer(line) + std::string(kApaceEndMarker), apacesocket::Clock::now() + 2s, error);
				}
				if (keep)
				{
					++index;
					continue;
				}
				apacesocket::CloseHandle(client.handle);
				clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(index));
			}
		}
		for (const Client& client : clients)
			apacesocket::CloseHandle(client.handle);
	}
}

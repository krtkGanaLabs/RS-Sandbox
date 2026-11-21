#include "ApaceSimulator.h"

#include <algorithm>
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

		const char* ExecFlag(const std::string& state)
		{
			return (state == "State_Running") ? "R" : (state == "State_Paused" || state == "State_Error") ? "P" : "-";
		}
	}

	ApaceSimulator::ApaceSimulator(std::chrono::milliseconds timePerNode) : perNode(timePerNode)
	{
		const std::string outOfRange = "target 480.0 is outside the travel range 0 to 300";
		processes.push_back(MakeProcess("DemoRun", { "Start", "MoveToPick", "WaitSettle", "MoveToPlace", "Finish" }, -1, ""));
		processes.push_back(MakeProcess("DemoFail", { "Start", "MoveToPick", "MoveToPlace", "WaitSettle", "Finish" }, 2, outOfRange));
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
			return "err nobody is logged in";
		if (!switches.licenceValid)
			return "err the licence does not allow execution";
		if (!switches.simulation)
			return "err global simulation is off";
		if (switches.resourceOnHardware)
			return "err 1 resource is on hardware";
		return {};
	}

	void ApaceSimulator::Reset(SimulatedProcess& process)
	{
		process.state = "State_Idle";
		process.current = -1;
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
			process.state = "State_Error";   // stays on the node: paused with an error
			return;
		}
		node.state = "State_Done";
		node.error.clear();
		if (process.current + 1 == static_cast<int>(process.nodes.size()))
		{
			process.state = "State_Done";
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

	std::string ApaceSimulator::AppState() const
	{
		std::string running;
		for (const SimulatedProcess& process : processes)
			if (process.state == "State_Running")
				running += (running.empty() ? "" : ",") + process.name;
		std::ostringstream text;
		text << "ok\nlogin=" << (switches.loggedIn ? 1 : 0) << "\nuser=" << (switches.loggedIn ? "simulator" : "")
			<< "\nsim=" << (switches.simulation ? 1 : 0)
			<< "\nresourcesSim=" << (switches.resourceOnHardware ? 5 : 6) << "\nresourcesHw=" << (switches.resourceOnHardware ? 1 : 0)
			<< "\nhw=" << (switches.resourceOnHardware ? "AxisZ" : "") << "\naxes=3"
			<< "\nlicence=" << (switches.licenceValid ? "valid" : "invalid")
			<< "\nexecActive=" << (AnyRunning() ? 1 : 0) << "\nrunning=" << running;
		return text.str();
	}

	std::string ApaceSimulator::ProcessList() const
	{
		std::string text = "ok";
		for (const SimulatedProcess& process : processes)
		{
			const int errors = static_cast<int>(std::count_if(process.nodes.begin(), process.nodes.end(),
				[](const SimulatedNode& node) { return node.state == "State_Error"; }));
			text += "\n" + process.name + "\t" + process.state + " exec=" + ExecFlag(process.state) + " err=" + std::to_string(errors);
		}
		return text;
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
			rows += "\n" + process.name + "/" + node.name + "\t" + node.id + "\t" + node.name + "\t" + node.type + "\t" + node.state + "\t0\t"
				+ (process.state == "State_Running" ? std::string() : node.error);   // error text only while nothing runs
		}
		return "ok " + process.name + "\t" + process.state + "\tautostart=0\tstandalone=1\tresettable=" + (process.state == "State_Running" ? "0" : "1")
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
		if (verb == "help")
			return "ok ping help process.list app.state process.state sim.on process.run process.pause process.continue process.step process.reset process.resetall axes.list axes.cmd quit";
		if (verb == "process.list")
			return ProcessList();
		if (verb == "app.state")
			return AppState();
		if (verb == "axes.list")
			return "ok\nAxisX\tsim\tpower=1\nAxisY\tsim\tpower=1\nAxisZ\t" + std::string(switches.resourceOnHardware ? "hw" : "sim") + "\tpower=1";
		if (verb == "axes.cmd")
			return (words.size() >= 3 && (words[2] == "Stop" || words[2] == "Atop" || words[2] == "PwrOn" || words[2] == "PwrOff")) ? "ok" : "err unknown axis command";
		if (verb == "quit")
		{
			if (AnyRunning() || !switches.loggedIn)
				return "ok";   // like APACE: accepted, then silently not done
			exitRequested = true;
			return "ok";
		}
		if (verb == "sim.on")
		{
			if (AnyRunning())
				return "err a process is running";
			switches.simulation = true;
			return "ok simulation on";
		}
		if (verb == "process.resetall")
		{
			const std::string refusal = RunRefusal();
			if (!refusal.empty())
				return refusal;
			for (SimulatedProcess& process : processes)
				Reset(process);
			return "ok reset " + std::to_string(processes.size());
		}

		const bool isProcessVerb = verb == "process.state" || verb == "process.run" || verb == "process.start" || verb == "process.pause"
			|| verb == "process.continue" || verb == "process.step" || verb == "process.reset";
		if (!isProcessVerb)
			return "err unknown verb";
		SimulatedProcess* process = Find(name);
		if (process == nullptr)
			return "err no process '" + name + "'";
		if (verb == "process.state")
			return ProcessState(*process, (words.size() > 2) ? words[2] : std::string());
		if (verb == "process.pause")
		{
			if (process->state != "State_Running")
				return "err not running";
			process->state = "State_Paused";
			return "ok paused";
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
				return "err already running";
			Start(*process);
			return "ok accepted";
		}
		if (verb == "process.continue")
		{
			if (process->state != "State_Paused")
				return "err not paused";
			process->state = "State_Running";
			return "ok continued";
		}
		if (verb == "process.reset")
		{
			if (process->state == "State_Running")
				return "err running";
			Reset(*process);
			return "ok reset";
		}
		// process.step <name> [ready|error|<node>...] [nobreak]
		if (process->current < 0)
			return "err not started";
		if (process->state != "State_Paused" && process->state != "State_Error")
			return "err not paused";
		const bool redoFailed = std::find(words.begin() + 2, words.end(), "error") != words.end();
		if (process->state == "State_Error")
		{
			if (!redoFailed)
				return "err the node failed; step with 'error' to run it again";
			process->state = "State_Paused";
		}
		FinishCurrentNode(*process, process->current == process->failingNode, process->failText);
		return "ok stepped";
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

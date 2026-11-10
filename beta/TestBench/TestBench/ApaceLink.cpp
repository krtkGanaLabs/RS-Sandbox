#include "ApaceLink.h"

#include "RSGuard/RSGuard.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <fstream>
#include <regex>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using SocketHandle = SOCKET;
static void CloseSocket(SocketHandle socket) { closesocket(socket); }
static bool ValidSocket(SocketHandle socket) { return socket != INVALID_SOCKET; }
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using SocketHandle = int;
static void CloseSocket(SocketHandle socket) { close(socket); }
static bool ValidSocket(SocketHandle socket) { return socket >= 0; }
#endif

namespace redsquirrel::testbench
{
    namespace
    {
        constexpr const char* kTerminator = "<<END>>";

        bool Matches(const std::string& text, const std::string& pattern)
        {
            try
            {
                return std::regex_search(text, std::regex(pattern));
            }
            catch (const std::regex_error&)
            {
                return false;
            }
        }

        bool StartsWithError(const std::string& reply)
        {
            return reply.rfind("err", 0) == 0;
        }
    }

    BenchSettings LoadBenchSettings(const std::filesystem::path& file, std::string& problem)
    {
        BenchSettings settings;
        std::ifstream stream(file, std::ios::binary);
        if (!stream)
            return settings;   // no file: defaults, and no probe, so nothing that moves can run
        const nlohmann::json document = nlohmann::json::parse(stream, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            problem = file.string() + " is not valid JSON";
            return settings;
        }
        settings.environment           = document.value("environment", settings.environment);
        settings.apaceHost             = document.value("apaceHost", settings.apaceHost);
        settings.apacePort             = document.value("apacePort", settings.apacePort);
        settings.replySeconds          = document.value("replySeconds", settings.replySeconds);
        settings.simulationProbeLine   = document.value("simulationProbeLine", "");
        settings.simulationProbeExpect = document.value("simulationProbeExpect", "");
        settings.machineProbeLine      = document.value("machineProbeLine", "");
        settings.machineProbeExpect    = document.value("machineProbeExpect", "");
        for (const auto& line : document.value("stopLines", nlohmann::json::array()))
            if (line.is_string())
                settings.stopLines.push_back(line.get<std::string>());
        for (const auto& folder : document.value("fileFolders", nlohmann::json::array()))
            if (folder.is_string())
                settings.fileFolders.emplace_back(folder.get<std::string>());

        if (settings.environment != "simulation" && settings.environment != "testbench")
        {
            problem = "environment must be \"simulation\" or \"testbench\"";
            settings.environment = "simulation";
        }
        // The probes must only read: they run before every line that may move something.
        for (std::string* probe : { &settings.simulationProbeLine, &settings.machineProbeLine })
        {
            if (probe->empty())
                continue;
            const auto decision = guard::Evaluate("testbench", *probe, guard::MachineState{});
            if (decision.verbClass != guard::VerbClass::Read)
            {
                problem = "a probe must be a read line; \"" + *probe + "\" is " + std::string(guard::ClassName(decision.verbClass));
                probe->clear();
            }
        }
        // Stop lines must be stops: nothing else is sent when a run goes wrong.
        std::erase_if(settings.stopLines, [&problem](const std::string& line) {
            const bool isStop = guard::Evaluate("testbench", line, guard::MachineState{}).verbClass == guard::VerbClass::Stop;
            if (!isStop)
                problem = "stopLines may only hold Stop or Abort lines; \"" + line + "\" was dropped";
            return !isStop;
        });
        if (settings.apaceHost != "127.0.0.1" && settings.apaceHost != "localhost")
        {
            problem = "apaceHost must be this PC (127.0.0.1): APACE's remote control has no sign-in";
            settings.apaceHost = "127.0.0.1";
        }
        return settings;
    }

    ApaceLink::ApaceLink(BenchSettings settings, std::function<std::string(const std::string&, std::string&)> sendLine)
        : m_settings(std::move(settings))
        , m_sendLine(std::move(sendLine))
    {
    }

    bool ApaceLink::Probe(std::string& why)
    {
        m_environmentConfirmed = false;
        const bool onBench = m_settings.environment == "testbench";
        const std::string& line   = onBench ? m_settings.machineProbeLine : m_settings.simulationProbeLine;
        const std::string& expect = onBench ? m_settings.machineProbeExpect : m_settings.simulationProbeExpect;
        if (line.empty() || expect.empty())
        {
            why = std::string("no ") + (onBench ? "machine" : "simulation") + " probe is set in bench.json, so nothing that moves or clicks may run";
            return false;
        }
        std::string error;
        const std::string reply = Transmit(line, error);
        if (!error.empty())
        {
            why = "the probe could not reach APACE: " + error;
            return false;
        }
        m_environmentConfirmed = !StartsWithError(reply) && Matches(reply, expect);
        if (!m_environmentConfirmed)
            why = std::string(onBench ? "this is not the declared test bench" : "the machine is not simulated") + " (probe answered: " +
                  reply.substr(0, 120) + ")";
        return m_environmentConfirmed;
    }

    std::vector<std::string> ApaceLink::StopAll()
    {
        std::vector<std::string> answers;
        for (const std::string& line : m_settings.stopLines)
        {
            if (guard::Evaluate("testbench", line, guard::MachineState{}).verbClass != guard::VerbClass::Stop)
                continue;
            std::string error;
            const std::string reply = Transmit(line, error);
            answers.push_back(line + " -> " + (error.empty() ? reply.substr(0, 80) : "no answer: " + error));
        }
        m_movedSinceStop = false;
        return answers;
    }

    ApaceOutcome ApaceLink::Send(const std::string& line, bool approvedLiteral, const std::filesystem::path& workingFolder)
    {
        ApaceOutcome outcome;
        guard::MachineState state;
        state.workingFolder  = workingFolder;
        state.allowedFolders = m_settings.fileFolders;

        // First the class with the machine taken as real; that tells whether simulation must be confirmed.
        guard::Decision decision = guard::Evaluate("testbench", line, state);
        outcome.verbClass = std::string(guard::ClassName(decision.verbClass));
        const bool needsSimulation = decision.verbClass == guard::VerbClass::Motion || decision.verbClass == guard::VerbClass::SimElseAsk ||
                                     decision.verbClass == guard::VerbClass::ProcessEdit || decision.verbClass == guard::VerbClass::Ask;
        if (decision.verdict == guard::Verdict::Refuse && !needsSimulation)
        {
            outcome.failed = true;
            outcome.why    = "refused by RS Guard: " + decision.reason;
            return outcome;
        }
        if (needsSimulation)
        {
            std::string why;
            if (!Probe(why))
            {
                outcome.failed = true;
                outcome.why    = "not sent: " + why;
                return outcome;
            }
            // Simulation: as RS Guard's simulated machine. Test bench: a real machine its owner armed for tests.
            state.globalSimulation = m_settings.environment == "simulation";
            state.armed            = m_settings.environment == "testbench";
            decision = guard::Evaluate("testbench", line, state);
        }
        if (decision.verdict == guard::Verdict::Ask && !approvedLiteral)
        {
            outcome.failed = true;
            outcome.why    = "not sent: \"" + line + "\" needs a person's approval; it runs only when written as is in an approved suite";
            return outcome;
        }
        if (decision.verdict == guard::Verdict::Refuse)
        {
            outcome.failed = true;
            outcome.why    = "refused by RS Guard: " + decision.reason;
            return outcome;
        }

        std::string error;
        outcome.reply = Transmit(line, error);
        outcome.sent  = error.empty();
        if (outcome.sent && (decision.verbClass == guard::VerbClass::Motion || decision.verbClass == guard::VerbClass::SimElseAsk))
            m_movedSinceStop = true;
        if (!error.empty())
        {
            outcome.failed = true;
            outcome.why    = "APACE did not answer: " + error;
            return outcome;
        }
        if (StartsWithError(outcome.reply))
        {
            outcome.failed = true;
            outcome.why    = "APACE answered: " + outcome.reply.substr(0, 200);
        }
        // A configuration line may swap simulation and hardware: check again before anything else runs.
        if (decision.verbClass == guard::VerbClass::Ask)
        {
            std::string why;
            if (!Probe(why))
            {
                outcome.simulationLost = true;   // the environment is not what it was: stop
                outcome.failed         = true;
                outcome.why            = "after \"" + line + "\": " + why + "; the run stops";
            }
        }
        return outcome;
    }

    std::string ApaceLink::Transmit(const std::string& line, std::string& error)
    {
        if (m_sendLine)
            return m_sendLine(line, error);

#ifdef _WIN32
        static const bool started = [] {
            WSADATA data;
            return WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }();
        if (!started)
        {
            error = "Winsock did not start";
            return {};
        }
#endif
        addrinfo hints{};
        hints.ai_family   = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* address = nullptr;
        if (getaddrinfo(m_settings.apaceHost.c_str(), std::to_string(m_settings.apacePort).c_str(), &hints, &address) != 0 || address == nullptr)
        {
            error = "cannot resolve " + m_settings.apaceHost;
            return {};
        }
        const SocketHandle socketHandle = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (!ValidSocket(socketHandle))
        {
            freeaddrinfo(address);
            error = "no socket";
            return {};
        }
#ifdef _WIN32
        const DWORD waitMs = static_cast<DWORD>(m_settings.replySeconds * 1000.0);
        setsockopt(socketHandle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&waitMs), sizeof(waitMs));
#else
        timeval wait{ static_cast<long>(m_settings.replySeconds), 0 };
        setsockopt(socketHandle, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
#endif
        const int connected = connect(socketHandle, address->ai_addr, static_cast<int>(address->ai_addrlen));
        freeaddrinfo(address);
        if (connected != 0)
        {
            CloseSocket(socketHandle);
            error = "APACE is not listening on port " + std::to_string(m_settings.apacePort) + " (is remote control enabled?)";
            return {};
        }
        const std::string message = line + "\n";
        if (send(socketHandle, message.c_str(), static_cast<int>(message.size()), 0) != static_cast<int>(message.size()))
        {
            CloseSocket(socketHandle);
            error = "the line could not be sent";
            return {};
        }
        std::string reply;
        char buffer[4096];
        while (reply.find(kTerminator) == std::string::npos)
        {
            const auto received = recv(socketHandle, buffer, sizeof(buffer), 0);
            if (received <= 0)
                break;
            reply.append(buffer, static_cast<std::size_t>(received));
        }
        CloseSocket(socketHandle);
        const std::size_t end = reply.find(kTerminator);
        if (end == std::string::npos)
        {
            error = "no complete reply within " + std::to_string(static_cast<int>(m_settings.replySeconds)) + " s";
            return reply;
        }
        reply.erase(end);
        while (!reply.empty() && (reply.back() == '\n' || reply.back() == '\r'))
            reply.pop_back();
        return reply;
    }
}

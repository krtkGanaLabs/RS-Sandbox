// A stand-in for APACE's remote-control hook, for tests and for trying suites on a PC without APACE.
// It answers the lines TestBench sends, keeps a log with time stamps like APACE's, and runs pretend processes:
// one that ends well, one whose name holds "Fail" (logs an error), one whose name holds "Hang" (never ends).
//
//   fake_apace --port 8790 --log fake.log [--processes "Calibrate,Fail_Check,Hang_Wait"] [--simulation on|off]
//              [--machine BENCH-07] [--process-seconds 1.5]
//
// It is not APACE: it moves nothing and only knows the lines below.

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketHandle = SOCKET;
static void CloseSocket(SocketHandle socket) { closesocket(socket); }
static bool ValidSocket(SocketHandle socket) { return socket != INVALID_SOCKET; }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketHandle = int;
static void CloseSocket(SocketHandle socket) { close(socket); }
static bool ValidSocket(SocketHandle socket) { return socket >= 0; }
#endif

namespace
{
    std::atomic<bool> g_running{ true };

    void OnSignal(int)
    {
        g_running = false;
    }

    std::string Stamp()
    {
        const auto now = std::chrono::system_clock::now();
        const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
        const long long milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &seconds);
#else
        localtime_r(&seconds, &local);
#endif
        char text[64];
        std::snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d:%02d.%03lld", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                      local.tm_hour, local.tm_min, local.tm_sec, milliseconds);
        return text;
    }

    struct Fake
    {
        std::string logFile = "fake_apace.log";
        std::vector<std::string> processes = { "Calibrate", "Fail_Check", "Hang_Wait" };
        bool simulation = true;
        std::string machine = "FAKE-BENCH";
        double processSeconds = 1.5;
        std::string opened;
        std::string running;
        std::chrono::steady_clock::time_point runningSince;
        bool quit = false;

        void Log(const std::string& level, const std::string& text)
        {
            std::ofstream(logFile, std::ios::app) << Stamp() << " " << level << " ProcessManager " << text << "\n";
        }

        // A pretend process ends after its seconds: well, with an error, or never.
        void Tick()
        {
            if (running.empty())
                return;
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - runningSince).count();
            if (running.find("Hang") != std::string::npos || elapsed < processSeconds)
                return;
            if (running.find("Fail") != std::string::npos)
                Log("ERROR", "Process " + running + " error: node 3 (Move) failed");
            else
                Log("INFO", "Process " + running + " finished");
            running.clear();
        }

        double Position() const
        {
            if (running.empty())
                return 0.0;
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - runningSince).count();
            return (100.0 * std::sin(elapsed * 3.0));
        }

        std::string Answer(const std::string& line)
        {
            std::istringstream words(line);
            std::string verb;
            words >> verb;
            std::string rest;
            std::getline(words, rest);
            if (!rest.empty() && rest.front() == ' ')
                rest.erase(0, 1);
            if (verb == "ping")
                return "ok pong";
            if (verb == "hello" || verb == "focus" || verb == "exists")
                return "ok";
            if (verb == "sysinfo")
                return "ok machine " + machine;
            if (verb == "log.file")
                return "ok " + logFile;
            if (verb == "get")
            {
                if (rest.find("Global simulation") != std::string::npos)
                    return std::string("ok ") + (simulation ? "true" : "false");
                if (rest.find("Position") != std::string::npos)
                    return "ok " + std::to_string(Position());
                return "ok 0";
            }
            if (verb == "process.list")
            {
                std::string text = "ok";
                for (const std::string& name : processes)
                    text += "\n" + name;
                return text;
            }
            if (verb == "process.open")
            {
                for (const std::string& name : processes)
                    if (name == rest)
                    {
                        opened = name;
                        Log("INFO", "Process " + name + " opened");
                        return "ok";
                    }
                return "err no process " + rest;
            }
            if (verb == "process.start")
            {
                if (!simulation)
                    return "err refused: the machine is not simulated";
                if (opened.empty())
                    return "err no process is open";
                running = opened;
                runningSince = std::chrono::steady_clock::now();
                Log("INFO", "Process " + running + " started");
                return "ok";
            }
            if (verb == "process.pause")
            {
                Log("INFO", "Process " + (running.empty() ? opened : running) + " paused");
                return "ok";
            }
            if (verb == "process.reset")
            {
                running.clear();
                Log("INFO", "Process " + opened + " reset");
                return "ok";
            }
            if (verb == "axes.cmd" && rest.find("Stop") != std::string::npos)
                return "ok";
            if (verb == "screenshot")
            {
                const std::size_t at = rest.find("path=");
                if (at != std::string::npos)
                    std::ofstream(rest.substr(at + 5), std::ios::binary) << "fake screenshot";
                return "ok";
            }
            if (verb == "quit")
            {
                quit = true;
                return "ok";
            }
            return "err unknown verb " + verb;
        }
    };

    std::string Option(int argc, char** argv, const char* name, const std::string& fallback)
    {
        for (int index = 1; index + 1 < argc; ++index)
            if (std::strcmp(argv[index], name) == 0)
                return argv[index + 1];
        return fallback;
    }

    bool Readable(SocketHandle socket, int milliseconds)
    {
#ifdef _WIN32
        WSAPOLLFD poller{ socket, POLLRDNORM, 0 };
        return WSAPoll(&poller, 1, milliseconds) > 0;
#else
        pollfd poller{ socket, POLLIN, 0 };
        return poll(&poller, 1, milliseconds) > 0;
#endif
    }
}

int main(int argc, char** argv)
{
    // A test can make it end at once with a chosen exit code (FAKE_APACE_EXIT=3), after a line on stderr; without it nothing changes.
    std::string exitText;
#ifdef _WIN32
    {
        char* value = nullptr;
        std::size_t length = 0;
        if (_dupenv_s(&value, &length, "FAKE_APACE_EXIT") == 0 && value != nullptr)
        {
            exitText = value;
            std::free(value);
        }
    }
#else
    if (const char* value = std::getenv("FAKE_APACE_EXIT"))
        exitText = value;
#endif
    if (!exitText.empty())
    {
        std::fprintf(stderr, "fake_apace: exiting with code %s\n", exitText.c_str());
        return std::atoi(exitText.c_str());
    }
    Fake fake;
    const int port = std::stoi(Option(argc, argv, "--port", "8790"));
    fake.logFile = Option(argc, argv, "--log", fake.logFile);
    fake.simulation = Option(argc, argv, "--simulation", "on") == "on";
    fake.machine = Option(argc, argv, "--machine", fake.machine);
    fake.processSeconds = std::stod(Option(argc, argv, "--process-seconds", "1.5"));
    const std::string list = Option(argc, argv, "--processes", "");
    if (!list.empty())
    {
        fake.processes.clear();
        std::istringstream names(list);
        for (std::string name; std::getline(names, name, ',');)
            fake.processes.push_back(name);
    }
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

#ifdef _WIN32
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    const SocketHandle listener = socket(AF_INET, SOCK_STREAM, 0);
    if (!ValidSocket(listener))
        return 1;
    int reuse = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // this PC only, as APACE's hook
    if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(listener, 4) != 0)
    {
        std::fprintf(stderr, "fake_apace: port %d is taken\n", port);
        return 1;
    }
    fake.Log("INFO", "APACE (fake) ready");
    std::printf("fake_apace listening on 127.0.0.1:%d\n", port);
    std::fflush(stdout);

    while (g_running && !fake.quit)
    {
        fake.Tick();
        if (!Readable(listener, 50))
            continue;
        const SocketHandle client = accept(listener, nullptr, nullptr);
        if (!ValidSocket(client))
            continue;
        std::string buffer;
        char chunk[1024];
        while (g_running && !fake.quit)
        {
            fake.Tick();
            if (!Readable(client, 50))
                continue;
            const auto received = recv(client, chunk, sizeof(chunk), 0);
            if (received <= 0)
                break;
            buffer.append(chunk, static_cast<std::size_t>(received));
            for (std::size_t end = buffer.find('\n'); end != std::string::npos; end = buffer.find('\n'))
            {
                std::string line = buffer.substr(0, end);
                buffer.erase(0, end + 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                const std::string reply = fake.Answer(line) + "\n<<END>>\n";
                send(client, reply.data(), static_cast<int>(reply.size()), 0);
            }
        }
        CloseSocket(client);
    }
    fake.Log("INFO", "APACE (fake) closed");
    CloseSocket(listener);
    return 0;
}

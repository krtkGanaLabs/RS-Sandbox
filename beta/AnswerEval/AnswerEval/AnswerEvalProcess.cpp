// Starting a command without a shell, so a question can never become a second command.

#include "AnswerEval.h"

#include <thread>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace redsquirrel::eval
{
#ifdef _WIN32
    namespace
    {
        std::wstring Wide(const std::string& text)
        {
            if (text.empty())
            {
                return {};
            }
            const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            std::wstring wide(static_cast<std::size_t>(size), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
            return wide;
        }

        // The quoting CommandLineToArgvW undoes: quotes doubled backslashes before a quote.
        void AppendQuoted(std::wstring& commandLine, const std::wstring& argument)
        {
            if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos)
            {
                commandLine += argument;
                return;
            }
            commandLine += L'"';
            for (auto letter = argument.begin();; ++letter)
            {
                std::size_t backslashes = 0;
                while (letter != argument.end() && *letter == L'\\')
                {
                    ++letter;
                    ++backslashes;
                }
                if (letter == argument.end())
                {
                    commandLine.append(backslashes * 2, L'\\');
                    break;
                }
                if (*letter == L'"')
                {
                    commandLine.append(backslashes * 2 + 1, L'\\');
                }
                else
                {
                    commandLine.append(backslashes, L'\\');
                }
                commandLine += *letter;
            }
            commandLine += L'"';
        }
    }

    ProcessOutput RunProcess(const std::vector<std::string>& arguments, const std::filesystem::path& workingFolder,
                             std::chrono::seconds timeout)
    {
        ProcessOutput result;
        if (arguments.empty())
        {
            return result;
        }
        std::wstring commandLine;
        for (std::size_t index = 0; index < arguments.size(); ++index)
        {
            if (index > 0)
            {
                commandLine += L' ';
            }
            AppendQuoted(commandLine, Wide(arguments[index]));
        }

        SECURITY_ATTRIBUTES inherit{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
        HANDLE              readEnd  = nullptr;
        HANDLE              writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &inherit, 0))
        {
            return result;
        }
        SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW startup{};
        startup.cb         = sizeof(startup);
        startup.dwFlags    = STARTF_USESTDHANDLES;
        startup.hStdOutput = writeEnd;
        startup.hStdError  = GetStdHandle(STD_ERROR_HANDLE);
        startup.hStdInput  = nullptr;

        PROCESS_INFORMATION process{};
        const std::wstring  folder = workingFolder.empty() ? std::wstring() : workingFolder.wstring();
        const auto          started = std::chrono::steady_clock::now();
        const BOOL created = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                            folder.empty() ? nullptr : folder.c_str(), &startup, &process);
        CloseHandle(writeEnd);
        if (!created)
        {
            CloseHandle(readEnd);
            return result;
        }

        std::thread reader([&] {
            char  buffer[4096];
            DWORD bytesRead = 0;
            while (ReadFile(readEnd, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0)
            {
                result.output.append(buffer, bytesRead);
            }
        });
        const DWORD waitMs = static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(timeout).count());
        if (WaitForSingleObject(process.hProcess, waitMs) == WAIT_TIMEOUT)
        {
            result.timedOut = true;
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, INFINITE);
        }
        reader.join();

        DWORD exitCode = 1;
        GetExitCodeProcess(process.hProcess, &exitCode);
        result.exitCode   = static_cast<int>(exitCode);
        result.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        CloseHandle(readEnd);
        return result;
    }
#else
    ProcessOutput RunProcess(const std::vector<std::string>& arguments, const std::filesystem::path& workingFolder,
                             std::chrono::seconds timeout)
    {
        ProcessOutput result;
        if (arguments.empty())
        {
            return result;
        }
        int pipeEnds[2];
        if (pipe(pipeEnds) != 0)
        {
            return result;
        }

        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, pipeEnds[1], STDOUT_FILENO);
        posix_spawn_file_actions_addclose(&actions, pipeEnds[0]);
        posix_spawn_file_actions_addclose(&actions, pipeEnds[1]);
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        if (!workingFolder.empty())
        {
            posix_spawn_file_actions_addchdir_np(&actions, workingFolder.c_str());
        }

        std::vector<char*> argv;
        for (const std::string& argument : arguments)
        {
            argv.push_back(const_cast<char*>(argument.c_str()));
        }
        argv.push_back(nullptr);

        const auto started = std::chrono::steady_clock::now();
        pid_t      child   = 0;
        const int  spawned = posix_spawnp(&child, argv[0], &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        close(pipeEnds[1]);
        if (spawned != 0)
        {
            close(pipeEnds[0]);
            return result;
        }

        const auto deadline = started + timeout;
        pollfd     readable{ pipeEnds[0], POLLIN, 0 };
        char       buffer[4096];
        while (true)
        {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (left.count() <= 0)
            {
                result.timedOut = true;
                kill(child, SIGKILL);
                break;
            }
            if (poll(&readable, 1, static_cast<int>(std::min<long long>(left.count(), 200))) > 0)
            {
                const ssize_t bytesRead = read(pipeEnds[0], buffer, sizeof(buffer));
                if (bytesRead <= 0)
                {
                    break; // end of output
                }
                result.output.append(buffer, static_cast<std::size_t>(bytesRead));
            }
        }
        close(pipeEnds[0]);

        int status = 0;
        waitpid(child, &status, 0);
        result.exitCode   = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        result.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        return result;
    }
#endif
}

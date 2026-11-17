#include "Support.h"

#include "Png.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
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

namespace redsquirrel::testbench
{
    namespace
    {
        std::atomic<bool> g_scriptsAllowed{ true };

        std::string LoweredText(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
            return text;
        }

        // A script interpreter or a script file, by name; both path separators, whatever the platform.
        bool NamesAScript(const std::string& program)
        {
            const std::size_t separator = program.find_last_of("/\\");
            std::string name = LoweredText(separator == std::string::npos ? program : program.substr(separator + 1));
            const std::size_t dot = name.rfind('.');
            const std::string extension = dot == std::string::npos ? std::string() : name.substr(dot);
            if (extension == ".ps1" || extension == ".cmd" || extension == ".bat" || extension == ".vbs" || extension == ".vbe" || extension == ".wsf")
                return true;
            if (extension == ".exe")
                name = name.substr(0, dot);
            for (const char* interpreter : { "powershell", "pwsh", "cmd", "wscript", "cscript", "mshta", "bash", "sh", "wsl" })
                if (name == interpreter)
                    return true;
            return false;
        }

        bool RefusedAsScript(const std::vector<std::string>& arguments, std::string& why)
        {
            if (g_scriptsAllowed.load() || arguments.empty() || !NamesAScript(arguments.front()))
                return false;
            why = "Scripts are off, so " + arguments.front() + " was not started (Settings > Run APACE > Allow scripts)";
            return true;
        }
    }

    bool ScriptsAllowed()
    {
        return g_scriptsAllowed.load();
    }

    void SetScriptsAllowed(bool allowed)
    {
        g_scriptsAllowed.store(allowed);
    }
    // ---- programs -----------------------------------------------------------------------------------

#ifdef _WIN32
    namespace
    {
        std::wstring Wide(const std::string& text)
        {
            if (text.empty())
                return {};
            const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            std::wstring wide(static_cast<std::size_t>(size), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
            return wide;
        }

        // The quoting CommandLineToArgvW undoes.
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
                commandLine.append(*letter == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
                commandLine += *letter;
            }
            commandLine += L'"';
        }
    }

    ProcessOutput RunProgram(const std::vector<std::string>& arguments, const std::filesystem::path& workingFolder,
                             std::chrono::milliseconds timeout)
    {
        ProcessOutput result;
        if (arguments.empty())
            return result;
        if (RefusedAsScript(arguments, result.output))
            return result;
        std::wstring commandLine;
        for (std::size_t index = 0; index < arguments.size(); ++index)
        {
            if (index > 0)
                commandLine += L' ';
            AppendQuoted(commandLine, Wide(arguments[index]));
        }
        SECURITY_ATTRIBUTES inherit{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
        HANDLE readEnd = nullptr;
        HANDLE writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &inherit, 0))
            return result;
        SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = writeEnd;
        startup.hStdError = writeEnd;
        startup.hStdInput = nullptr;
        PROCESS_INFORMATION process{};
        const std::wstring folder = workingFolder.empty() ? std::wstring() : workingFolder.wstring();
        const auto started = std::chrono::steady_clock::now();
        const BOOL created = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                            folder.empty() ? nullptr : folder.c_str(), &startup, &process);
        CloseHandle(writeEnd);
        if (!created)
        {
            CloseHandle(readEnd);
            result.output = "could not start " + arguments[0];
            return result;
        }
        result.started = true;
        std::thread reader([&] {
            char buffer[4096];
            DWORD bytesRead = 0;
            while (ReadFile(readEnd, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0)
                result.output.append(buffer, bytesRead);
        });
        if (WaitForSingleObject(process.hProcess, static_cast<DWORD>(timeout.count())) == WAIT_TIMEOUT)
        {
            result.timedOut = true;
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, INFINITE);
        }
        reader.join();
        DWORD exitCode = 1;
        GetExitCodeProcess(process.hProcess, &exitCode);
        result.exitCode = static_cast<int>(exitCode);
        result.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        CloseHandle(readEnd);
        return result;
    }
#else
    ProcessOutput RunProgram(const std::vector<std::string>& arguments, const std::filesystem::path& workingFolder,
                             std::chrono::milliseconds timeout)
    {
        ProcessOutput result;
        if (arguments.empty())
            return result;
        if (RefusedAsScript(arguments, result.output))
            return result;
        int pipeEnds[2];
        if (pipe(pipeEnds) != 0)
            return result;
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, pipeEnds[1], STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&actions, pipeEnds[1], STDERR_FILENO);
        posix_spawn_file_actions_addclose(&actions, pipeEnds[0]);
        posix_spawn_file_actions_addclose(&actions, pipeEnds[1]);
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        if (!workingFolder.empty())
            posix_spawn_file_actions_addchdir_np(&actions, workingFolder.c_str());
        std::vector<char*> argv;
        for (const std::string& argument : arguments)
            argv.push_back(const_cast<char*>(argument.c_str()));
        argv.push_back(nullptr);

        const auto started = std::chrono::steady_clock::now();
        pid_t child = 0;
        const int spawned = posix_spawnp(&child, argv[0], &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        close(pipeEnds[1]);
        if (spawned != 0)
        {
            close(pipeEnds[0]);
            result.output = "could not start " + arguments[0];
            return result;
        }
        result.started = true;
        const auto deadline = started + timeout;
        pollfd readable{ pipeEnds[0], POLLIN, 0 };
        char buffer[4096];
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
                    break;
                result.output.append(buffer, static_cast<std::size_t>(bytesRead));
            }
        }
        close(pipeEnds[0]);
        int status = 0;
        waitpid(child, &status, 0);
        result.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        result.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        return result;
    }
#endif

    // ---- SHA-256 ------------------------------------------------------------------------------------

    std::string Sha256Hex(const std::string& data)
    {
        static constexpr std::array<std::uint32_t, 64> k = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
            0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
            0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
            0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
            0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
            0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
        std::array<std::uint32_t, 8> hash = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
        const auto rotate = [](std::uint32_t value, int bits) { return ((value >> bits) | (value << (32 - bits))); };

        std::string message = data;
        const std::uint64_t bitLength = static_cast<std::uint64_t>(data.size()) * 8;
        message += static_cast<char>(0x80);
        while (message.size() % 64 != 56)
            message += '\0';
        for (int shift = 56; shift >= 0; shift -= 8)
            message += static_cast<char>((bitLength >> shift) & 0xff);

        for (std::size_t chunk = 0; chunk < message.size(); chunk += 64)
        {
            std::array<std::uint32_t, 64> words{};
            for (int index = 0; index < 16; ++index)
                for (int byte = 0; byte < 4; ++byte)
                    words[index] = (words[index] << 8) | static_cast<unsigned char>(message[chunk + index * 4 + byte]);
            for (int index = 16; index < 64; ++index)
            {
                const std::uint32_t small0 = rotate(words[index - 15], 7) ^ rotate(words[index - 15], 18) ^ (words[index - 15] >> 3);
                const std::uint32_t small1 = rotate(words[index - 2], 17) ^ rotate(words[index - 2], 19) ^ (words[index - 2] >> 10);
                words[index] = words[index - 16] + small0 + words[index - 7] + small1;
            }
            std::array<std::uint32_t, 8> state = hash;
            for (int index = 0; index < 64; ++index)
            {
                const std::uint32_t big1 = rotate(state[4], 6) ^ rotate(state[4], 11) ^ rotate(state[4], 25);
                const std::uint32_t choose = (state[4] & state[5]) ^ (~state[4] & state[6]);
                const std::uint32_t first = state[7] + big1 + choose + k[index] + words[index];
                const std::uint32_t big0 = rotate(state[0], 2) ^ rotate(state[0], 13) ^ rotate(state[0], 22);
                const std::uint32_t majority = (state[0] & state[1]) ^ (state[0] & state[2]) ^ (state[1] & state[2]);
                const std::uint32_t second = big0 + majority;
                state = { first + second, state[0], state[1], state[2], state[3] + first, state[4], state[5], state[6] };
            }
            for (int index = 0; index < 8; ++index)
                hash[index] += state[index];
        }
        std::string hex;
        char digits[9];
        for (const std::uint32_t value : hash)
        {
            std::snprintf(digits, sizeof(digits), "%08x", value);
            hex += digits;
        }
        return hex;
    }

    // ---- screenshots ---------------------------------------------------------------------------------

    bool CaptureDesktopRgb(int& width, int& height, std::vector<unsigned char>& rgb, std::string& why)
    {
#ifdef _WIN32
        const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        HDC screen = GetDC(nullptr);
        if (screen == nullptr || width <= 0 || height <= 0)
        {
            if (screen != nullptr)
                ReleaseDC(nullptr, screen);
            why = "no desktop to capture (a scheduled task without a signed-in session has none)";
            return false;
        }
        HDC memory = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
        HGDIOBJ previous = SelectObject(memory, bitmap);
        const BOOL copied = BitBlt(memory, 0, 0, width, height, screen, left, top, SRCCOPY | CAPTUREBLT);
        BITMAPINFOHEADER header{};
        header.biSize = sizeof(header);
        header.biWidth = width;
        header.biHeight = -height;   // top row first
        header.biPlanes = 1;
        header.biBitCount = 24;
        header.biCompression = BI_RGB;
        const std::size_t rowBytes = static_cast<std::size_t>((width * 3 + 3) & ~3);
        std::vector<unsigned char> pixels(rowBytes * static_cast<std::size_t>(height));
        const int rows = GetDIBits(memory, bitmap, 0, static_cast<UINT>(height), pixels.data(), reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS);
        SelectObject(memory, previous);
        DeleteObject(bitmap);
        DeleteDC(memory);
        ReleaseDC(nullptr, screen);
        if (!copied || rows != height)
        {
            why = "the desktop could not be read";
            return false;
        }
        rgb.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3);
        for (int row = 0; row < height; ++row)
            for (int column = 0; column < width; ++column)
            {
                const unsigned char* bgr = &pixels[rowBytes * static_cast<std::size_t>(row) + static_cast<std::size_t>(column) * 3];
                unsigned char* out = &rgb[(static_cast<std::size_t>(row) * static_cast<std::size_t>(width) + static_cast<std::size_t>(column)) * 3];
                out[0] = bgr[2];
                out[1] = bgr[1];
                out[2] = bgr[0];
            }
        return true;
#else
        width = 0;
        height = 0;
        rgb.clear();
        why = "desktop screenshots are taken on Windows only";
        return false;
#endif
    }

    bool CaptureDesktop(const std::filesystem::path& file, std::string& why)
    {
        int width = 0;
        int height = 0;
        std::vector<unsigned char> rgb;
        if (!CaptureDesktopRgb(width, height, rgb, why))
            return false;
        if (!WriteBytes(file, EncodePng(width, height, rgb)))
        {
            why = "could not write " + file.string();
            return false;
        }
        return true;
    }

    std::string NowUtc()
    {
        const std::time_t now = std::time(nullptr);
        std::tm parts{};
#ifdef _WIN32
        gmtime_s(&parts, &now);
#else
        gmtime_r(&now, &parts);
#endif
        char text[32];
        std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
        return text;
    }

    std::string FileStamp()
    {
        const std::time_t now = std::time(nullptr);
        std::tm parts{};
#ifdef _WIN32
        localtime_s(&parts, &now);
#else
        localtime_r(&now, &parts);
#endif
        char text[32];
        std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &parts);
        return text;
    }

    std::string LocalStamp()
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

    // ---- programs left running ---------------------------------------------------------------------

    StartedProgram::~StartedProgram()
    {
        if (m_started && Running())
            Stop(2.0);
#ifdef _WIN32
        if (m_process != nullptr)
            CloseHandle(static_cast<HANDLE>(m_process));
#endif
    }

#ifdef _WIN32
    bool StartedProgram::Start(const std::vector<std::string>& arguments, const std::filesystem::path& workingFolder,
                               const std::filesystem::path& outputFile, std::string& why)
    {
        if (arguments.empty() || m_started)
        {
            why = arguments.empty() ? "no program" : "already started";
            return false;
        }
        if (RefusedAsScript(arguments, why))
            return false;
        std::wstring commandLine;
        for (std::size_t index = 0; index < arguments.size(); ++index)
        {
            if (index > 0)
                commandLine += L' ';
            AppendQuoted(commandLine, Wide(arguments[index]));
        }
        SECURITY_ATTRIBUTES inherit{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
        HANDLE output = CreateFileW(outputFile.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        if (output != INVALID_HANDLE_VALUE)
        {
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = output;
            startup.hStdError = output;
        }
        PROCESS_INFORMATION process{};
        const std::wstring folder = workingFolder.empty() ? std::wstring() : workingFolder.wstring();
        const BOOL created = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, output != INVALID_HANDLE_VALUE, 0, nullptr,
                                            folder.empty() ? nullptr : folder.c_str(), &startup, &process);
        if (output != INVALID_HANDLE_VALUE)
            CloseHandle(output);
        if (!created)
        {
            why = "could not start " + arguments[0] + " (error " + std::to_string(GetLastError()) + ")";
            return false;
        }
        CloseHandle(process.hThread);
        m_process = process.hProcess;
        m_processId = process.dwProcessId;
        m_started = true;
        return true;
    }

    bool StartedProgram::Running()
    {
        if (!m_started || m_process == nullptr)
            return false;
        if (WaitForSingleObject(static_cast<HANDLE>(m_process), 0) == WAIT_TIMEOUT)
            return true;
        DWORD exitCode = 0;
        GetExitCodeProcess(static_cast<HANDLE>(m_process), &exitCode);
        m_exitCode = static_cast<int>(exitCode);
        return false;
    }

    namespace
    {
        BOOL CALLBACK CloseWindowOf(HWND window, LPARAM processId)
        {
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner == static_cast<DWORD>(processId) && IsWindowVisible(window))
                PostMessageW(window, WM_CLOSE, 0, 0);
            return TRUE;
        }
    }

    bool StartedProgram::Stop(double graceSeconds)
    {
        if (!Running())
            return true;
        EnumWindows(CloseWindowOf, static_cast<LPARAM>(m_processId));
        if (WaitForSingleObject(static_cast<HANDLE>(m_process), static_cast<DWORD>(graceSeconds * 1000.0)) == WAIT_OBJECT_0)
        {
            Running();
            return true;
        }
        TerminateProcess(static_cast<HANDLE>(m_process), 1);
        WaitForSingleObject(static_cast<HANDLE>(m_process), 5000);
        Running();
        return false;
    }
#else
    bool StartedProgram::Start(const std::vector<std::string>& arguments, const std::filesystem::path& workingFolder,
                               const std::filesystem::path& outputFile, std::string& why)
    {
        if (arguments.empty() || m_started)
        {
            why = arguments.empty() ? "no program" : "already started";
            return false;
        }
        if (RefusedAsScript(arguments, why))
            return false;
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        const std::string output = outputFile.string();
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, output.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        if (!workingFolder.empty())
            posix_spawn_file_actions_addchdir_np(&actions, workingFolder.c_str());
        std::vector<char*> argv;
        for (const std::string& argument : arguments)
            argv.push_back(const_cast<char*>(argument.c_str()));
        argv.push_back(nullptr);
        pid_t child = 0;
        const int spawned = posix_spawnp(&child, argv[0], &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        if (spawned != 0)
        {
            why = "could not start " + arguments[0];
            return false;
        }
        m_processId = child;
        m_started = true;
        return true;
    }

    bool StartedProgram::Running()
    {
        if (!m_started || m_processId <= 0)
            return false;
        int status = 0;
        const pid_t done = waitpid(m_processId, &status, WNOHANG);
        if (done == 0)
            return true;
        if (done == m_processId)
            m_exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        m_processId = 0;
        return false;
    }

    bool StartedProgram::Stop(double graceSeconds)
    {
        if (!Running())
            return true;
        kill(m_processId, SIGTERM);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<long long>(graceSeconds * 1000.0));
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (!Running())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        kill(m_processId, SIGKILL);
        int status = 0;
        waitpid(m_processId, &status, 0);
        m_processId = 0;
        return false;
    }
#endif
}

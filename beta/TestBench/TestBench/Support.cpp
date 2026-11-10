#include "Support.h"

#include <array>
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

    bool CaptureDesktop(const std::filesystem::path& file, std::string& why)
    {
#ifdef _WIN32
        const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        HDC screen = GetDC(nullptr);
        if (screen == nullptr || width <= 0 || height <= 0)
        {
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
        header.biHeight = height;   // bottom-up rows, as BMP stores them
        header.biPlanes = 1;
        header.biBitCount = 24;
        header.biCompression = BI_RGB;
        const DWORD rowBytes = static_cast<DWORD>((width * 3 + 3) & ~3);
        std::vector<unsigned char> pixels(static_cast<std::size_t>(rowBytes) * static_cast<std::size_t>(height));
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
        BITMAPFILEHEADER fileHeader{};
        fileHeader.bfType = 0x4D42;
        fileHeader.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
        fileHeader.bfSize = fileHeader.bfOffBits + static_cast<DWORD>(pixels.size());
        std::ofstream stream(file, std::ios::binary);
        stream.write(reinterpret_cast<const char*>(&fileHeader), sizeof(fileHeader));
        stream.write(reinterpret_cast<const char*>(&header), sizeof(header));
        stream.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
        if (!stream)
        {
            why = "could not write " + file.string();
            return false;
        }
        return true;
#else
        (void)file;
        why = "desktop screenshots are taken on Windows only";
        return false;
#endif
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
}

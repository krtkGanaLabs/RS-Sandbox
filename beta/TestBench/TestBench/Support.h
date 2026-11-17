#pragma once

// TestBench support: programs without a shell, SHA-256 for approvals, desktop screenshots.

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace redsquirrel::testbench
{
    struct ProcessOutput
    {
        int         exitCode   = -1;
        bool        started    = false;
        bool        timedOut   = false;
        long long   durationMs = 0;
        std::string output;   // stdout and stderr together, as a console shows them
    };

    // While scripts are off, RunProgram and StartedProgram::Start refuse a script interpreter (powershell, pwsh, cmd, wscript,
    // cscript, mshta, bash, sh, wsl) or a .ps1, .cmd, .bat, .vbs, .vbe, .wsf file, and say so. Allowed until the host turns them
    // off (RedSquirrel sets this from its Allow scripts setting). Any thread.
    bool ScriptsAllowed();
    void SetScriptsAllowed(bool allowed);

    // Starts arguments[0] with the arguments as given (no shell, so nothing in them becomes a second command).
    // Stopped after the timeout.
    ProcessOutput RunProgram(const std::vector<std::string>& arguments, const std::filesystem::path& workingFolder,
                             std::chrono::milliseconds timeout);

    std::string Sha256Hex(const std::string& data);

    // The whole desktop as 8-bit RGB, top row first. False (with why) where it cannot: other systems, no desktop session.
    bool CaptureDesktopRgb(int& width, int& height, std::vector<unsigned char>& rgb, std::string& why);
    // The same as a PNG file.
    bool CaptureDesktop(const std::filesystem::path& file, std::string& why);

    std::string NowUtc();               // 2026-11-10T00:15:00Z
    std::string FileStamp();            // 20261110-001500, for folder names
    std::string LocalStamp();           // 2026-11-10 01:30:05.250, this PC's clock, as logs write it

    // A program left running while the run goes on (APACE, a helper). No shell; what it prints goes to outputFile.
    // Stop asks it to close (its windows get WM_CLOSE, or SIGTERM), then ends it after graceSeconds.
    class StartedProgram
    {
    public:
        StartedProgram() = default;
        StartedProgram(const StartedProgram&) = delete;
        StartedProgram& operator=(const StartedProgram&) = delete;
        ~StartedProgram();

        bool Start(const std::vector<std::string>& arguments, const std::filesystem::path& workingFolder,
                   const std::filesystem::path& outputFile, std::string& why);
        bool Running();
        // True when it ended on the request; false when it had to be ended.
        bool Stop(double graceSeconds);
        int ExitCode() const { return m_exitCode; }

    private:
        bool m_started = false;
        int m_exitCode = -1;
#ifdef _WIN32
        void* m_process = nullptr;
        unsigned long m_processId = 0;
#else
        int m_processId = 0;
#endif
    };
}

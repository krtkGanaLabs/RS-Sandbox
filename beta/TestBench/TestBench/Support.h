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

    // Starts arguments[0] with the arguments as given (no shell, so nothing in them becomes a second command).
    // Stopped after the timeout.
    ProcessOutput RunProgram(const std::vector<std::string>& arguments, const std::filesystem::path& workingFolder,
                             std::chrono::milliseconds timeout);

    std::string Sha256Hex(const std::string& data);

    // The whole desktop as a BMP file. False (with why) where it cannot: other systems, no desktop session.
    bool CaptureDesktop(const std::filesystem::path& file, std::string& why);

    std::string NowUtc();               // 2026-11-10T00:15:00Z
    std::string FileStamp();            // 20261110-001500, for folder names
}

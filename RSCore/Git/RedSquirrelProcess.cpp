#include "RedSquirrelProcess.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cwchar>
#include <cwctype>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <fstream>
#include <sstream>

#include "RedSquirrelActionLog.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelThreads.h"
#ifdef REDSQUIRREL_WITH_TESTBENCH
#include "TestBench/Support.h"
#endif

namespace redsquirrel
{
	namespace
	{
		std::atomic<bool> scriptsAllowed{ true };

		std::string Lowered(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		// A program that is refused while scripts are off: sets error and returns true.
		bool RefusedAsScript(const std::string& program, std::string& error)
		{
			if (ScriptsAllowed() || !IsScriptProgram(program))
				return false;
			error = "Scripts are off, so " + program + " was not started (Settings > Run APACE > Allow scripts)";
			return true;
		}

		// ---- The action log (RedSquirrelActionLog.h): this file is its one choke point for processes. ----

		std::string ProgramName(const std::string& program)
		{
			const std::size_t slash = program.find_last_of("/\\");
			std::string name = Lowered((slash == std::string::npos) ? program : program.substr(slash + 1));
			if (name.size() > 4 && name.compare(name.size() - 4, 4, ".exe") == 0)
				name.erase(name.size() - 4);
			return name;
		}

		std::string CommandText(const std::string& program, const std::vector<std::string>& arguments)
		{
			std::string text = program;
			for (const std::string& argument : arguments)
				text += (argument.find_first_of(" \t\"") == std::string::npos && !argument.empty()) ? (" " + argument) : (" \"" + argument + "\"");
			if (text.size() > 600)
				text = text.substr(0, 600) + "...";
			return text;
		}

		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r");
			if (first == std::string::npos)
				return {};
			return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
		}

		// The config file a repository folder uses (a worktree's .git file points to its own folder, whose commondir holds the config).
		std::filesystem::path GitConfigFile(const std::filesystem::path& repository)
		{
			std::error_code problem;
			const std::filesystem::path dotGit = repository / ".git";
			if (std::filesystem::is_directory(dotGit, problem))
				return (dotGit / "config");
			std::ifstream pointer(dotGit);
			std::string line;
			if (!std::getline(pointer, line) || line.rfind("gitdir:", 0) != 0)
				return {};
			std::filesystem::path gitDir = std::filesystem::path(Trimmed(line.substr(7)));
			if (gitDir.is_relative())
				gitDir = repository / gitDir;
			std::ifstream common(gitDir / "commondir");
			if (std::getline(common, line))
			{
				std::filesystem::path commonDir = std::filesystem::path(Trimmed(line));
				if (commonDir.is_relative())
					commonDir = gitDir / commonDir;
				return (commonDir / "config");
			}
			return (gitDir / "config");
		}

		// The remotes of a repository as {name, url}, in file order.
		std::vector<std::pair<std::string, std::string>> ConfiguredRemotes(const std::filesystem::path& repository)
		{
			std::vector<std::pair<std::string, std::string>> remotes;
			const std::filesystem::path config = GitConfigFile(repository);
			if (config.empty())
				return remotes;
			std::ifstream stream(config);
			std::string line, section;
			while (std::getline(stream, line))
			{
				line = Trimmed(line);
				if (!line.empty() && line.front() == '[')
				{
					const std::size_t quote = line.find('"');
					const std::size_t closing = line.rfind('"');
					section = (line.rfind("[remote ", 0) == 0 && quote != std::string::npos && closing > quote) ? line.substr(quote + 1, closing - quote - 1) : std::string();
					continue;
				}
				if (!section.empty() && line.rfind("url", 0) == 0)
				{
					const std::size_t equals = line.find('=');
					if (equals != std::string::npos && Trimmed(line.substr(3, equals - 3)).empty())
						remotes.emplace_back(section, Trimmed(line.substr(equals + 1)));
				}
			}
			return remotes;
		}

		// For `git fetch ...`: the hosts it asks, from the remote's address with the credentials left out; empty when it is not a fetch
		// or the remote is a local path. What git does inside itself (redirects, submodules) is out of reach by design.
		std::string FetchHosts(const std::vector<std::string>& arguments, const std::filesystem::path& folder, std::string& remoteNames)
		{
			std::filesystem::path repository = folder;
			std::size_t fetchAt = arguments.size();
			for (std::size_t index = 0; index < arguments.size(); ++index)
			{
				if (arguments[index] == "-C" && index + 1 < arguments.size())
					repository = repository.empty() ? std::filesystem::path(arguments[index + 1]) : (repository / std::filesystem::path(arguments[index + 1]));
				else if (arguments[index] == "-c")
					++index;   // its value
				else if (!arguments[index].empty() && arguments[index].front() != '-')
				{
					if (arguments[index] == "fetch")
						fetchAt = index;
					break;
				}
			}
			if (fetchAt == arguments.size())
				return {};
			std::string positional;
			bool everyRemote = false;
			for (std::size_t index = fetchAt + 1; index < arguments.size(); ++index)
			{
				if (arguments[index] == "--all")
					everyRemote = true;
				else if (!arguments[index].empty() && arguments[index].front() != '-' && positional.empty())
					positional = arguments[index];
			}
			std::vector<std::pair<std::string, std::string>> asked;   // {name, address}
			if (!positional.empty() && !everyRemote)
			{
				asked.emplace_back(positional, positional);
				for (const auto& [name, address] : ConfiguredRemotes(repository))
					if (name == positional)
						asked.back().second = address;
			}
			else
			{
				const auto remotes = ConfiguredRemotes(repository);
				for (const auto& remote : remotes)
					if (everyRemote || remote.first == "origin" || remotes.size() == 1)
						asked.push_back(remote);
			}
			std::string hosts;
			for (const auto& [name, address] : asked)
			{
				const std::string host = ActionHostOf(address);
				if (host.empty())
					continue;
				hosts += (hosts.empty() ? "" : ", ") + host;
				remoteNames += (remoteNames.empty() ? "" : ", ") + name;
			}
			return hosts;
		}

		std::string ResultText(const ProcessResult& result)
		{
			if (result.errors.rfind("Scripts are off", 0) == 0)
				return ("refused: " + result.errors);
			if (result.timedOut)
				return "timeout";
			if (result.exitCode == -1 && !result.errors.empty() && result.output.empty())
				return ("not started: " + result.errors.substr(0, 160));
			return ("exit " + std::to_string(result.exitCode));
		}

		void RecordProcessAction(const std::string& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder,
			const ProcessResult& result, std::chrono::steady_clock::time_point started)
		{
			const bool git = (ProgramName(program) == "git");
			const std::string resultText = ResultText(result);
			ActionRecordAt(git ? ActionKind::Git : ActionKind::Process, CommandText(program, arguments), resultText, started);
			if (!git)
				return;
			std::string remoteNames;
			const std::string hosts = FetchHosts(arguments, folder, remoteNames);
			if (!hosts.empty())
				ActionRecordAt(ActionKind::Outbound, hosts, resultText, started, "git fetch " + remoteNames);
		}
	}

	// The app is closing: every running and every later RunProcess is cut short (see StopAllProcesses).
	static std::atomic<bool>& StopFlag()
	{
		static std::atomic<bool> stop{ false };
		return stop;
	}

	static std::atomic<std::size_t>& StartCounter()
	{
		static std::atomic<std::size_t> started{ 0 };
		return started;
	}

	std::size_t ProcessStartCount() { return StartCounter().load(); }

	void StopAllProcesses() { StopFlag() = true; }
	void ResumeProcessesForTests() { StopFlag() = false; }

	static ProcessResult RunProcessPlatform(const std::string& program, const std::vector<std::string>& arguments,
		const std::filesystem::path& folder, const std::string& input, std::chrono::milliseconds timeout, const ProcessEnvironment& environment,
		const std::atomic<bool>* cancel);

	// The one entry per process: the platform functions below do the work, this logs what was asked and how it ended.
	ProcessResult RunProcess(const std::string& program, const std::vector<std::string>& arguments,
		const std::filesystem::path& folder, const std::string& input, std::chrono::milliseconds timeout, const ProcessEnvironment& environment,
		const std::atomic<bool>* cancel)
	{
		const std::chrono::steady_clock::time_point started = ActionClock();
		if (StopFlag().load())
		{
			// Closing: nothing new starts. One line per refusal, so a request that was cut short is visible in the log.
			ProcessResult refused;
			refused.errors = "stopped: the app is closing";
			Log(LogLevel::Info, "Process refused while closing: " + ProgramName(program));
			return refused;
		}
		StartCounter().fetch_add(1);
		// Always a flag: the child then lives in a job (or its own group) that StopAllProcesses can kill with what it started.
		ProcessResult result = RunProcessPlatform(program, arguments, folder, input, timeout, environment, cancel != nullptr ? cancel : &StopFlag());
		RecordProcessAction(program, arguments, folder, result, started);
		return result;
	}

	// A program that keeps running gets its one entry when it starts; the Run APACE runner logs its end.
	bool ChildProcess::Start(const std::string& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder,
		std::string& error, bool mergeErrors, const ProcessEnvironment& environment)
	{
		const std::chrono::steady_clock::time_point started = ActionClock();
		const bool begun = StartPlatform(program, arguments, folder, error, mergeErrors, environment);
		const std::string resultText = begun ? std::string("started") : (error.rfind("Scripts are off", 0) == 0 ? ("refused: " + error) : ("not started: " + error.substr(0, 160)));
		ActionRecordAt((ProgramName(program) == "git") ? ActionKind::Git : ActionKind::Process, CommandText(program, arguments), resultText, started);
		return begun;
	}

	bool ScriptsAllowed()
	{
		return scriptsAllowed.load();
	}

	void SetScriptsAllowed(bool allowed)
	{
		scriptsAllowed.store(allowed);
#ifdef REDSQUIRREL_WITH_TESTBENCH
		testbench::SetScriptsAllowed(allowed);   // TestBench starts its own programs, among them a suite's PowerShell steps
#endif
	}

	bool IsScriptProgram(const std::string& program)
	{
		// Both separators, whatever the platform: a Windows path is checked the same on any machine.
		const std::size_t lastSeparator = program.find_last_of("/\\");
		const std::filesystem::path path(lastSeparator == std::string::npos ? program : program.substr(lastSeparator + 1));
		const std::string extension = Lowered(path.extension().string());
		if (extension == ".ps1" || extension == ".cmd" || extension == ".bat" || extension == ".vbs" || extension == ".vbe" || extension == ".wsf")
			return true;
		const std::string name = Lowered(extension == ".exe" ? path.stem().string() : path.filename().string());
		for (const char* interpreter : { "powershell", "pwsh", "cmd", "wscript", "cscript", "mshta", "bash", "sh", "wsl" })
			if (name == interpreter)
				return true;
		return false;
	}

#ifdef _WIN32
	namespace
	{
		std::wstring Wide(const std::string& text)
		{
			if (text.empty())
				return {};
			const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			std::wstring wide(static_cast<std::size_t>(length), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
			return wide;
		}

		// One argument quoted the way the C runtime splits a command line again.
		void AppendQuoted(std::wstring& line, const std::wstring& argument)
		{
			if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos)
			{
				line += argument;
				return;
			}
			line += L'"';
			std::size_t backslashes = 0;
			for (const wchar_t character : argument)
			{
				if (character == L'\\')
				{
					++backslashes;
					continue;
				}
				line.append(character == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
				backslashes = 0;
				line += character;
			}
			line.append(backslashes * 2, L'\\');
			line += L'"';
		}

		// Starts the child with only these handles inherited. With plain handle inheritance the child would
		// also get the pipe ends another thread is making for its own child at that moment, keep them open,
		// and that thread's read would wait for this child to end.
		// The parent's environment with these variables set: a block CreateProcessW takes (sorted, double-zero ended).
		std::vector<wchar_t> EnvironmentBlock(const ProcessEnvironment& environment)
		{
			std::vector<std::wstring> entries;
			const auto lowerName = [](const std::wstring& entry)
			{
				std::wstring name = entry.substr(0, entry.find(L'=', 1));
				std::transform(name.begin(), name.end(), name.begin(), [](wchar_t letter) { return static_cast<wchar_t>(towlower(letter)); });
				return name;
			};
			std::vector<std::wstring> replaced;
			for (const auto& [name, value] : environment)
				replaced.push_back(lowerName(Wide(name) + L"="));
			if (wchar_t* current = GetEnvironmentStringsW(); current != nullptr)
			{
				for (const wchar_t* entry = current; *entry != L'\0'; entry += wcslen(entry) + 1)
					if (std::find(replaced.begin(), replaced.end(), lowerName(entry)) == replaced.end())
						entries.push_back(entry);
				FreeEnvironmentStringsW(current);
			}
			for (const auto& [name, value] : environment)
				entries.push_back(Wide(name) + L"=" + Wide(value));
			std::sort(entries.begin(), entries.end(), [&lowerName](const std::wstring& left, const std::wstring& right) { return lowerName(left) < lowerName(right); });
			std::vector<wchar_t> block;
			for (const std::wstring& entry : entries)
			{
				block.insert(block.end(), entry.begin(), entry.end());
				block.push_back(L'\0');
			}
			block.push_back(L'\0');
			return block;
		}

		BOOL StartChild(std::wstring& commandLine, const std::filesystem::path& folder, const STARTUPINFOW& startup,
			std::vector<HANDLE> handles, PROCESS_INFORMATION& process, const ProcessEnvironment& environment = {})
		{
			std::sort(handles.begin(), handles.end());
			handles.erase(std::unique(handles.begin(), handles.end()), handles.end());   // the list takes each handle once
			handles.erase(std::remove_if(handles.begin(), handles.end(), [](HANDLE handle) { return handle == nullptr || handle == INVALID_HANDLE_VALUE; }),
				handles.end());
			SIZE_T size = 0;
			InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
			std::vector<char> buffer(size);
			const auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
			if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size))
				return FALSE;
			STARTUPINFOEXW extended{};
			extended.StartupInfo = startup;
			extended.StartupInfo.cb = sizeof(extended);
			extended.lpAttributeList = attributes;
			const BOOL started = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(), handles.size() * sizeof(HANDLE),
				nullptr, nullptr)
				&& CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
					environment.empty() ? nullptr : EnvironmentBlock(environment).data(), folder.empty() ? nullptr : folder.c_str(), &extended.StartupInfo, &process);
			DeleteProcThreadAttributeList(attributes);
			return started;
		}

		// The command line Windows runs. An .exe is started as it is. A .cmd or .bat (npx and many other
		// tools) needs cmd.exe, which reads & | < > ^ % ! " as its own syntax, so such a line takes only plain
		// arguments and nothing can be chained onto it.
		bool BuildCommandLine(const std::string& program, const std::vector<std::string>& arguments, std::wstring& line, std::string& error)
		{
			const std::wstring wideProgram = Wide(program);
			wchar_t found[MAX_PATH] = {};
			std::wstring extension = std::filesystem::path(wideProgram).extension().wstring();
			for (wchar_t& character : extension)
				character = static_cast<wchar_t>(std::towlower(character));
			std::wstring script;
			if (extension == L".cmd" || extension == L".bat")
				script = wideProgram;
			else if (extension.empty() && SearchPathW(nullptr, wideProgram.c_str(), L".exe", MAX_PATH, found, nullptr) == 0)
			{
				for (const wchar_t* candidate : { L".cmd", L".bat" })
					if (script.empty() && SearchPathW(nullptr, wideProgram.c_str(), candidate, MAX_PATH, found, nullptr) != 0)
						script = found;
			}
			line.clear();
			if (script.empty())
			{
				AppendQuoted(line, wideProgram);
				for (const std::string& argument : arguments)
				{
					line += L' ';
					AppendQuoted(line, Wide(argument));
				}
				return true;
			}
			if (!ScriptsAllowed())
			{
				error = "Scripts are off, so " + program + " was not started (Settings > Run APACE > Allow scripts)";
				return false;
			}
			for (const std::string& argument : arguments)
				if (argument.find_first_of("&|<>^%!\"\r\n") != std::string::npos)
				{
					error = program + " is a .cmd or .bat script; its arguments cannot hold & | < > ^ % ! or quotes";
					return false;
				}
			line = L"cmd.exe /d /s /c \"";
			AppendQuoted(line, script);
			for (const std::string& argument : arguments)
			{
				line += L' ';
				AppendQuoted(line, Wide(argument));
			}
			line += L'"';
			return true;
		}

		void ReadAll(HANDLE pipe, std::string& into)
		{
			char buffer[4096];
			DWORD read = 0;
			while (ReadFile(pipe, buffer, sizeof(buffer), &read, nullptr) && read > 0)
				into.append(buffer, read);
		}
	}

	static ProcessResult RunProcessPlatform(const std::string& program, const std::vector<std::string>& arguments,
		const std::filesystem::path& folder, const std::string& input, std::chrono::milliseconds timeout, const ProcessEnvironment& environment,
		const std::atomic<bool>* cancel)
	{
		AssertNotUiThread("process");
		ProcessResult result;
		if (RefusedAsScript(program, result.errors))
			return result;
		SECURITY_ATTRIBUTES inherit{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
		HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr, errRead = nullptr, errWrite = nullptr;
		if (!CreatePipe(&inRead, &inWrite, &inherit, 0) || !CreatePipe(&outRead, &outWrite, &inherit, 0)
			|| !CreatePipe(&errRead, &errWrite, &inherit, 0))
		{
			result.errors = "Could not create the pipes for " + program;
			return result;
		}
		// Our ends stay in this process only.
		SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
		SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
		SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);

		std::wstring commandLine;
		if (!BuildCommandLine(program, arguments, commandLine, result.errors))
		{
			for (HANDLE handle : { inRead, inWrite, outRead, outWrite, errRead, errWrite })
				CloseHandle(handle);
			return result;
		}
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdInput = inRead;
		startup.hStdOutput = outWrite;
		startup.hStdError = errWrite;
		PROCESS_INFORMATION process{};
		const BOOL started = StartChild(commandLine, folder, startup, { inRead, outWrite, errWrite }, process, environment);
		CloseHandle(inRead);
		CloseHandle(outWrite);
		CloseHandle(errWrite);
		if (!started)
		{
			CloseHandle(inWrite);
			CloseHandle(outRead);
			CloseHandle(errRead);
			result.errors = "Could not start " + program + " (is it on the PATH?)";
			return result;
		}

		// With a cancel flag the child (and what it starts, e.g. cmd.exe running vcvars) lives in a job that dies together.
		HANDLE job = nullptr;
		if (cancel != nullptr)
		{
			job = CreateJobObjectW(nullptr, nullptr);
			if (job != nullptr)
				AssignProcessToJobObject(job, process.hProcess);
		}

		std::thread writer([&] {
			DWORD written = 0;
			if (!input.empty())
				WriteFile(inWrite, input.data(), static_cast<DWORD>(input.size()), &written, nullptr);
			CloseHandle(inWrite);
		});
		std::thread errorReader([&] { ReadAll(errRead, result.errors); });
		std::thread outputReader([&] { ReadAll(outRead, result.output); });

		const auto deadline = std::chrono::steady_clock::now() + timeout;
		while (true)
		{
			if ((cancel != nullptr && cancel->load()) || StopFlag().load())
			{
				if (job != nullptr)
					TerminateJobObject(job, 1);
				TerminateProcess(process.hProcess, 1);
				WaitForSingleObject(process.hProcess, INFINITE);
				break;
			}
			const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
			if (left.count() <= 0)
			{
				if (job != nullptr)
					TerminateJobObject(job, 1);
				TerminateProcess(process.hProcess, 1);
				WaitForSingleObject(process.hProcess, INFINITE);
				result.timedOut = true;
				break;
			}
			const DWORD slice = static_cast<DWORD>(cancel != nullptr ? std::min<long long>(left.count(), 50) : left.count());
			if (WaitForSingleObject(process.hProcess, slice) == WAIT_OBJECT_0)
				break;
		}
		writer.join();
		outputReader.join();
		errorReader.join();
		DWORD exitCode = 1;
		GetExitCodeProcess(process.hProcess, &exitCode);
		result.exitCode = static_cast<int>(exitCode);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		if (job != nullptr)
			CloseHandle(job);
		CloseHandle(outRead);
		CloseHandle(errRead);
		return result;
	}
#else
	static ProcessResult RunProcessPlatform(const std::string& program, const std::vector<std::string>& arguments,
		const std::filesystem::path& folder, const std::string& input, std::chrono::milliseconds timeout, const ProcessEnvironment& environment,
		const std::atomic<bool>* cancel)
	{
		AssertNotUiThread("process");
		ProcessResult result;
		if (RefusedAsScript(program, result.errors))
			return result;
		int inPipe[2], outPipe[2], errPipe[2];
		if (pipe(inPipe) != 0 || pipe(outPipe) != 0 || pipe(errPipe) != 0)
		{
			result.errors = "Could not create the pipes for " + program;
			return result;
		}
		std::vector<char*> argv;
		argv.push_back(const_cast<char*>(program.c_str()));
		for (const std::string& argument : arguments)
			argv.push_back(const_cast<char*>(argument.c_str()));
		argv.push_back(nullptr);

		const pid_t child = fork();
		if (child == 0)
		{
			if (cancel != nullptr)
				setpgid(0, 0);   // its own group, so a cancel reaches what it starts too
			dup2(inPipe[0], STDIN_FILENO);
			dup2(outPipe[1], STDOUT_FILENO);
			dup2(errPipe[1], STDERR_FILENO);
			for (const int descriptor : { inPipe[0], inPipe[1], outPipe[0], outPipe[1], errPipe[0], errPipe[1] })
				close(descriptor);
			if (!folder.empty() && chdir(folder.c_str()) != 0)
				_exit(126);
			for (const auto& [name, value] : environment)
				setenv(name.c_str(), value.c_str(), 1);
			execvp(program.c_str(), argv.data());
			_exit(127);
		}
		if (cancel != nullptr && child > 0)
			setpgid(child, child);
		close(inPipe[0]);
		close(outPipe[1]);
		close(errPipe[1]);
		if (child < 0)
		{
			close(inPipe[1]);
			close(outPipe[0]);
			close(errPipe[0]);
			result.errors = "Could not start " + program;
			return result;
		}

		std::thread writer([&] {
			signal(SIGPIPE, SIG_IGN);   // a program that does not read its input must not end us
			std::size_t sent = 0;
			while (sent < input.size())
			{
				const ssize_t written = write(inPipe[1], input.data() + sent, input.size() - sent);
				if (written <= 0)
					break;
				sent += static_cast<std::size_t>(written);
			}
			close(inPipe[1]);
		});

		const auto deadline = std::chrono::steady_clock::now() + timeout;
		pollfd pipes[2] = { { outPipe[0], POLLIN, 0 }, { errPipe[0], POLLIN, 0 } };
		std::string* targets[2] = { &result.output, &result.errors };
		int open = 2;
		while (open > 0)
		{
			const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
			if ((cancel != nullptr && cancel->load()) || StopFlag().load())
			{
				kill(-child, SIGKILL);
				kill(child, SIGKILL);
				break;
			}
			if (left.count() <= 0)
			{
				if (cancel != nullptr)
					kill(-child, SIGKILL);
				kill(child, SIGKILL);
				result.timedOut = true;
				break;
			}
			const int waitMilliseconds = static_cast<int>(cancel != nullptr ? std::min<long long>(left.count(), 50) : left.count());
			if (poll(pipes, 2, waitMilliseconds) < 0)
				break;
			for (int index = 0; index < 2; ++index)
			{
				if (pipes[index].fd < 0 || pipes[index].revents == 0)
					continue;
				char buffer[4096];
				const ssize_t read = ::read(pipes[index].fd, buffer, sizeof(buffer));
				if (read > 0)
					targets[index]->append(buffer, static_cast<std::size_t>(read));
				else
				{
					close(pipes[index].fd);
					pipes[index].fd = -1;
					--open;
				}
			}
		}
		for (const pollfd& stillOpen : pipes)
			if (stillOpen.fd >= 0)
				close(stillOpen.fd);
		int status = 0;
		waitpid(child, &status, 0);
		writer.join();
		result.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
		if (result.exitCode == 127 && result.output.empty() && result.errors.empty())
			result.errors = "Could not start " + program + " (is it on the PATH?)";
		return result;
	}
#endif

	ChildProcess::~ChildProcess()
	{
		Stop();
	}

	std::optional<std::string> ChildProcess::ReadLine(std::chrono::milliseconds timeout)
	{
		std::unique_lock lock(mutex);
		lineReady.wait_for(lock, timeout, [this] { return !lines.empty() || ended; });
		if (lines.empty())
			return std::nullopt;
		std::string line = std::move(lines.front());
		lines.pop_front();
		return line;
	}

	bool ChildProcess::Running() const
	{
		std::scoped_lock lock(mutex);
		return !ended;
	}

	void ChildProcess::ReadOutput()
	{
		std::string partial;
		char buffer[4096];
		while (true)
		{
#ifdef _WIN32
			DWORD read = 0;
			if (!ReadFile(output, buffer, sizeof(buffer), &read, nullptr) || read == 0)
				break;
#else
			const ssize_t read = ::read(output, buffer, sizeof(buffer));
			if (read <= 0)
				break;
#endif
			partial.append(buffer, static_cast<std::size_t>(read));
			for (std::size_t end = partial.find('\n'); end != std::string::npos; end = partial.find('\n'))
			{
				std::string line = partial.substr(0, end);
				partial.erase(0, end + 1);
				if (!keepCarriageReturns && !line.empty() && line.back() == '\r')
					line.pop_back();
				std::scoped_lock lock(mutex);
				lines.push_back(std::move(line));
				lineReady.notify_all();
			}
		}
		std::scoped_lock lock(mutex);
		ended = true;
		lineReady.notify_all();
	}

#ifdef _WIN32
	bool ChildProcess::StartPlatform(const std::string& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder,
		std::string& error, bool mergeErrors, const ProcessEnvironment& environment)
	{
		Stop();
		if (RefusedAsScript(program, error))
			return false;
		SECURITY_ATTRIBUTES inherit{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
		HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr;
		if (!CreatePipe(&inRead, &inWrite, &inherit, 0) || !CreatePipe(&outRead, &outWrite, &inherit, 0))
		{
			error = "Could not create the pipes for " + program;
			return false;
		}
		SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
		SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
		std::wstring commandLine;
		if (!BuildCommandLine(program, arguments, commandLine, error))
		{
			for (HANDLE handle : { inRead, inWrite, outRead, outWrite })
				CloseHandle(handle);
			return false;
		}
		HANDLE nowhere = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdInput = inRead;
		startup.hStdOutput = outWrite;
		startup.hStdError = mergeErrors ? outWrite : nowhere;
		PROCESS_INFORMATION created{};
		const BOOL started = StartChild(commandLine, folder, startup, { inRead, outWrite, startup.hStdError }, created, environment);
		CloseHandle(inRead);
		CloseHandle(outWrite);
		if (nowhere != INVALID_HANDLE_VALUE)
			CloseHandle(nowhere);
		if (!started)
		{
			CloseHandle(inWrite);
			CloseHandle(outRead);
			error = "Could not start " + program + " (is it on the PATH?)";
			return false;
		}
		CloseHandle(created.hThread);
		process = created.hProcess;
		input = inWrite;
		output = outRead;
		{
			std::scoped_lock lock(mutex);
			ended = false;
			lines.clear();
		}
		reader = std::thread([this] { ReadOutput(); });
		return true;
	}

	bool ChildProcess::WriteLine(const std::string& line)
	{
		if (input == nullptr)
			return false;
		const std::string text = line + "\n";
		DWORD written = 0;
		return (WriteFile(input, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size());
	}

	void ChildProcess::Stop()
	{
		if (input != nullptr)
		{
			CloseHandle(input);   // most servers end when their input closes
			input = nullptr;
		}
		if (process != nullptr)
		{
			exitCode = -1;
			if (WaitForSingleObject(process, 1000) == WAIT_TIMEOUT)
				TerminateProcess(process, 1);
			else if (DWORD code = 0; GetExitCodeProcess(process, &code))
				exitCode = static_cast<int>(code);
			WaitForSingleObject(process, INFINITE);
			CloseHandle(process);
			process = nullptr;
		}
		if (reader.joinable())
			reader.join();
		if (output != nullptr)
		{
			CloseHandle(output);
			output = nullptr;
		}
	}
#else
	bool ChildProcess::StartPlatform(const std::string& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder,
		std::string& error, bool mergeErrors, const ProcessEnvironment& environment)
	{
		Stop();
		if (RefusedAsScript(program, error))
			return false;
		int inPipe[2], outPipe[2];
		if (pipe(inPipe) != 0 || pipe(outPipe) != 0)
		{
			error = "Could not create the pipes for " + program;
			return false;
		}
		std::vector<char*> argv;
		argv.push_back(const_cast<char*>(program.c_str()));
		for (const std::string& argument : arguments)
			argv.push_back(const_cast<char*>(argument.c_str()));
		argv.push_back(nullptr);
		const pid_t child = fork();
		if (child == 0)
		{
			dup2(inPipe[0], STDIN_FILENO);
			dup2(outPipe[1], STDOUT_FILENO);
			const int nowhere = mergeErrors ? -1 : open("/dev/null", O_WRONLY);
			dup2(mergeErrors ? outPipe[1] : nowhere, STDERR_FILENO);
			for (const int descriptor : { inPipe[0], inPipe[1], outPipe[0], outPipe[1] })
				close(descriptor);
			if (!folder.empty() && chdir(folder.c_str()) != 0)
				_exit(126);
			for (const auto& [name, value] : environment)
				setenv(name.c_str(), value.c_str(), 1);
			execvp(program.c_str(), argv.data());
			_exit(127);
		}
		close(inPipe[0]);
		close(outPipe[1]);
		if (child < 0)
		{
			close(inPipe[1]);
			close(outPipe[0]);
			error = "Could not start " + program;
			return false;
		}
		signal(SIGPIPE, SIG_IGN);   // a server that went away must not end us
		processId = child;
		input = inPipe[1];
		output = outPipe[0];
		{
			std::scoped_lock lock(mutex);
			ended = false;
			lines.clear();
		}
		reader = std::thread([this] { ReadOutput(); });
		return true;
	}

	bool ChildProcess::WriteLine(const std::string& line)
	{
		if (input < 0)
			return false;
		const std::string text = line + "\n";
		std::size_t sent = 0;
		while (sent < text.size())
		{
			const ssize_t written = write(input, text.data() + sent, text.size() - sent);
			if (written <= 0)
				return false;
			sent += static_cast<std::size_t>(written);
		}
		return true;
	}

	void ChildProcess::Stop()
	{
		if (input >= 0)
		{
			close(input);   // most servers end when their input closes
			input = -1;
		}
		if (processId > 0)
		{
			int status = 0;
			exitCode = -1;
			pid_t reaped = 0;
			for (int waited = 0; waited < 100 && (reaped = waitpid(processId, &status, WNOHANG)) == 0; ++waited)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			if (reaped == processId && WIFEXITED(status))
				exitCode = WEXITSTATUS(status);
			else if (reaped == 0)
			{
				kill(processId, SIGKILL);
				waitpid(processId, &status, 0);
			}
			processId = -1;
		}
		if (reader.joinable())
			reader.join();
		if (output >= 0)
		{
			close(output);
			output = -1;
		}
	}
#endif
}

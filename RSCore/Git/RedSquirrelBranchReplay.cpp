#include "RedSquirrelBranchReplay.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>

#include "RedSquirrelGitPlace.h"
#include "RedSquirrelGitService.h"
#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	using Json = nlohmann::json;

	namespace
	{
		std::string Trim(const std::string& text)
		{
			std::size_t start = 0;
			std::size_t end = text.size();
			while (start < end && std::isspace(static_cast<unsigned char>(text[start])))
				++start;
			while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1])))
				--end;
			return text.substr(start, end - start);
		}

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			std::string line;
			while (std::getline(stream, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(line);
			}
			return lines;
		}

		std::vector<std::string> Split(const std::string& text, char separator)
		{
			std::vector<std::string> parts;
			std::string part;
			for (const char character : text)
			{
				if (character == separator)
				{
					parts.push_back(part);
					part.clear();
				}
				else
					part += character;
			}
			parts.push_back(part);
			return parts;
		}

		std::string Short(const std::string& hash)
		{
			return hash.substr(0, 7);
		}

		std::string Replace(std::string text, const std::string& what, const std::string& with)
		{
			for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + with.size()))
				text.replace(at, what.size(), with);
			return text;
		}

		std::string Today()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[16];
			std::strftime(text, sizeof(text), "%Y-%m-%d", &local);
			return text;
		}

		bool StartsWith(const std::string& text, const std::string& prefix)
		{
			return text.rfind(prefix, 0) == 0;
		}

		// A marker line of a conflict: seven of the character, then the end of the line or a space.
		bool IsMarker(const std::string& line, char character)
		{
			if (line.size() < 7)
				return false;
			for (int index = 0; index < 7; ++index)
				if (line[static_cast<std::size_t>(index)] != character)
					return false;
			return (line.size() == 7 || line[7] == ' ');
		}

		// Conflict markers count only as the ordered triple <<<<<<< ... ======= ... >>>>>>>; a lone ======= (a Markdown
		// heading underline) or a stray <<<<<<< line is text.
		bool HasMarkers(const std::string& text)
		{
			int part = 0;
			for (const std::string& line : Lines(text))
			{
				if (part == 0 && IsMarker(line, '<'))
					part = 1;
				else if (part == 1 && IsMarker(line, '='))
					part = 2;
				else if (part == 2 && IsMarker(line, '>'))
					return true;
			}
			return false;
		}

		// A path git printed (UTF-8) as a path of this system: on Windows a plain std::string would be read as ANSI.
		std::filesystem::path Utf8Path(const std::string& text)
		{
			return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
		}

		// git's messages untranslated, so what it says can be read here.
		const ProcessEnvironment kEnglish = { { "LC_ALL", "C" }, { "LANGUAGE", "C" } };

		std::string ReadFile(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		// A subject without what a squash or a merge adds around it, in lower case: "Merged PR 12: Fix x" -> "fix x".
		std::string NormalSubject(std::string subject)
		{
			static const std::regex prefix(R"(^(merged pr \d+:\s*|merge pull request #\d+[^:]*:\s*|squashed?:\s*))", std::regex::icase);
			static const std::regex suffix(R"(\s*\(#\d+\)\s*$)");
			subject = std::regex_replace(subject, prefix, "");
			subject = std::regex_replace(subject, suffix, "");
			std::transform(subject.begin(), subject.end(), subject.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return Trim(subject);
		}

		// The changed lines of a diff, without the file headers and blank lines, for comparing two commits.
		std::set<std::string> ChangedLines(const std::string& diff)
		{
			std::set<std::string> lines;
			for (const std::string& line : Lines(diff))
			{
				if (line.empty() || StartsWith(line, "+++") || StartsWith(line, "---"))
					continue;
				if (line[0] != '+' && line[0] != '-')
					continue;
				const std::string body = Trim(line.substr(1));
				if (!body.empty())
					lines.insert(std::string(1, line[0]) + body);
			}
			return lines;
		}

		bool Overlaps(const std::vector<std::string>& left, const std::vector<std::string>& right)
		{
			for (const std::string& file : left)
				if (std::find(right.begin(), right.end(), file) != right.end())
					return true;
			return false;
		}

		bool GlobAt(const std::string& path, std::size_t pathAt, const std::string& glob, std::size_t globAt)
		{
			while (globAt < glob.size())
			{
				if (glob.compare(globAt, 2, "**") == 0)
				{
					std::size_t next = globAt + 2;
					if (next < glob.size() && glob[next] == '/')
						++next;   // "**/" also matches no folder at all
					for (std::size_t from = pathAt; from <= path.size(); ++from)
						if (GlobAt(path, from, glob, next))
							return true;
					return false;
				}
				if (glob[globAt] == '*')
				{
					for (std::size_t from = pathAt; from <= path.size(); ++from)
					{
						if (GlobAt(path, from, glob, globAt + 1))
							return true;
						if (from < path.size() && path[from] == '/')
							break;
					}
					return false;
				}
				if (pathAt >= path.size())
					return false;
				if (glob[globAt] == '?' ? path[pathAt] == '/' : glob[globAt] != path[pathAt])
					return false;
				++pathAt;
				++globAt;
			}
			return (pathAt == path.size());
		}

		std::vector<std::string> StringList(const Json& value)
		{
			std::vector<std::string> list;
			if (value.is_array())
				for (const Json& item : value)
					if (item.is_string())
						list.push_back(item.get<std::string>());
			return list;
		}

		constexpr const char* kStateFile = "redsquirrel-replay.json";
		const std::vector<std::string> kDiff3 = { "-c", "merge.conflictStyle=diff3" };
	}

	std::string HideCredentials(const std::string& text)
	{
		static const std::regex credentials(R"(([A-Za-z][A-Za-z0-9+.\-]*://)[^\s/@]+@)");
		return std::regex_replace(text, credentials, "$1");
	}

	std::string ReplayCommand::Line() const
	{
		std::string line = program;
		for (const std::string& argument : arguments)
		{
			const bool plain = !argument.empty() && argument.find_first_of(" \t\"'$&|;<>()`\\*?!#") == std::string::npos;
			if (plain)
			{
				line += " " + argument;
				continue;
			}
			std::string quoted = "\"";
			for (const char character : argument)
			{
				if (character == '"' || character == '\\' || character == '$' || character == '`')
					quoted += '\\';
				quoted += character;
			}
			line += " " + quoted + "\"";
		}
		return line;
	}

	const char* ReplayStepName(ReplayStep step)
	{
		static const char* const names[] = { "check", "fetch", "backup", "list", "start", "pick", "verify", "push" };
		return names[static_cast<int>(step)];
	}

	const char* ReplayStepTitle(ReplayStep step)
	{
		static const char* const titles[] = { "Check the repository", "Fetch the server", "Back up the branch", "Choose the commits",
			"Start a new branch", "Pick the commits", "Verify", "Push" };
		return titles[static_cast<int>(step)];
	}

	std::string ReplayResult::CommandText() const
	{
		std::string text;
		for (const ReplayCommand& command : commands)
			text += command.Line() + "\n";
		return text;
	}

	std::string ReplayResult::OutputText() const
	{
		std::string text;
		for (const ReplayCommand& command : commands)
		{
			text += "$ " + command.Line() + "\n";
			if (!command.output.empty())
				text += command.output + "\n";
			if (!command.ok)
				text += "(exit code " + std::to_string(command.exitCode) + ")\n";
		}
		return text;
	}

	Json ReplayResult::ToJson() const
	{
		Json ran = Json::array();
		for (const ReplayCommand& command : commands)
			ran.push_back({ { "command", command.Line() }, { "output", command.output }, { "ok", command.ok }, { "exitCode", command.exitCode } });
		return { { "step", ReplayStepName(step) }, { "ok", ok }, { "summary", summary }, { "problem", problem }, { "notes", notes },
			{ "conflict", conflict }, { "commands", ran } };
	}

	const char* SkipReasonText(SkipReason reason)
	{
		switch (reason)
		{
		case SkipReason::InMaster:
			return "already in master (certain)";
		case SkipReason::MaybeSquashed:
			return "maybe squashed (check)";
		case SkipReason::RevertPair:
			return "add/revert pair";
		default:
			return "";
		}
	}

	const char* SkipReasonName(SkipReason reason)
	{
		switch (reason)
		{
		case SkipReason::InMaster:
			return "in_master";
		case SkipReason::MaybeSquashed:
			return "maybe_squashed";
		case SkipReason::RevertPair:
			return "revert_pair";
		default:
			return "";
		}
	}

	// ---- setup ------------------------------------------------------------------------------------------------------

	ReplaySetup ReplaySetupFromJson(const Json& json, std::string& problem)
	{
		ReplaySetup setup;
		if (!json.is_object())
		{
			problem = "The replay setup is not a JSON object";
			return setup;
		}
		const auto text = [&json](const char* key, std::string& into)
		{
			if (json.contains(key) && json[key].is_string() && !json[key].get<std::string>().empty())
				into = json[key].get<std::string>();
		};
		text("remote", setup.remote);
		text("mainBranch", setup.mainBranch);
		text("backupPattern", setup.backupPattern);
		text("newBranchPattern", setup.newBranchPattern);
		for (const char* key : { "build", "test" })
		{
			if (!json.contains(key))
				continue;
			if (!json[key].is_array())
			{
				problem = std::string("\"") + key + "\" must be a list: the program, then each argument (no shell line)";
				continue;
			}
			(std::string(key) == "build" ? setup.buildCommand : setup.testCommand) = StringList(json[key]);
		}
		setup.checklist = StringList(json.value("checklist", Json::array()));
		for (const Json& rule : json.value("conflictRules", Json::array()))
		{
			const std::string glob = rule.value("glob", std::string());
			const std::string take = rule.value("take", std::string());
			if (glob.empty() || (take != "master" && take != "mine"))
			{
				problem = "A conflict rule needs a glob and take \"master\" or \"mine\"";
				continue;
			}
			setup.conflictRules.push_back({ glob, take });
		}
		if (const std::string bad = BranchNameProblem(setup.mainBranch) + BranchNameProblem(setup.remote); !bad.empty())
		{
			problem = bad;
			setup.remote = "origin";
			setup.mainBranch = "master";
		}
		return setup;
	}

	Json ReplaySetupToJson(const ReplaySetup& setup)
	{
		Json rules = Json::array();
		for (const ReplayConflictRule& rule : setup.conflictRules)
			rules.push_back({ { "glob", rule.glob }, { "take", rule.take } });
		return { { "$schema", "rs-schema/replay.schema.json" }, { "version", 1 }, { "remote", setup.remote }, { "mainBranch", setup.mainBranch },
			{ "backupPattern", setup.backupPattern }, { "newBranchPattern", setup.newBranchPattern }, { "conflictRules", rules },
			{ "build", setup.buildCommand }, { "test", setup.testCommand }, { "checklist", setup.checklist } };
	}

	ReplaySetup ReadReplaySetup(const std::filesystem::path& root, const std::filesystem::path& userDataFolder, std::string& problem)
	{
		std::error_code error;
		const std::filesystem::path team = root / ".redsquirrel" / "replay.json";
		if (std::filesystem::exists(team, error))
		{
			const Json json = Json::parse(ReadFile(team), nullptr, false);
			ReplaySetup setup = ReplaySetupFromJson(json, problem);
			setup.source = ".redsquirrel/replay.json";
			return setup;
		}
		const std::filesystem::path mine = userDataFolder / "replay.json";
		if (!userDataFolder.empty() && std::filesystem::exists(mine, error))
		{
			const Json json = Json::parse(ReadFile(mine), nullptr, false);
			const Json repositories = json.is_object() ? json.value("repositories", Json::object()) : Json::object();
			const std::string key = std::filesystem::weakly_canonical(root, error).generic_string();
			for (const std::string& name : { key, root.generic_string(), std::string("default") })
				if (repositories.contains(name))
				{
					ReplaySetup setup = ReplaySetupFromJson(repositories[name], problem);
					setup.source = "UserData/replay.json";
					return setup;
				}
		}
		return ReplaySetup();
	}

	bool PathMatchesGlob(const std::string& path, const std::string& glob)
	{
		if (glob.empty())
			return false;
		if (glob.find('/') == std::string::npos)
		{
			// No folder in the pattern: it matches the file name in any folder, as in .gitignore.
			const std::size_t slash = path.rfind('/');
			return GlobAt(slash == std::string::npos ? path : path.substr(slash + 1), 0, glob, 0);
		}
		return GlobAt(path, 0, glob, 0);
	}

	std::string ConflictRuleFor(const ReplaySetup& setup, const std::string& path)
	{
		for (const ReplayConflictRule& rule : setup.conflictRules)
			if (PathMatchesGlob(path, rule.glob))
				return rule.take;
		return std::string();
	}

	std::string BranchNameProblem(const std::string& name)
	{
		if (name.empty())
			return "No branch name";
		if (name.front() == '-')
			return "A branch name cannot start with '-': " + name;
		if (name.find("..") != std::string::npos || name.find("@{") != std::string::npos || name.back() == '/' || name.back() == '.')
			return "Not a valid branch name: " + name;
		for (const char character : name)
			if (static_cast<unsigned char>(character) <= ' ' || std::string("~^:?*[\\").find(character) != std::string::npos)
				return "Not a valid branch name: " + name;
		return std::string();
	}

	// ---- state ------------------------------------------------------------------------------------------------------

	Json ReplayState::ToJson() const
	{
		return { { "originalBranch", originalBranch }, { "originalHead", originalHead }, { "backupBranch", backupBranch },
			{ "backupVerified", backupVerified }, { "base", base }, { "newBranch", newBranch }, { "started", started }, { "picks", picks },
			{ "pickSubjects", pickSubjects }, { "pickFiles", pickFiles }, { "groups", groups }, { "picked", picked }, { "groupEnd", groupEnd },
			{ "skipped", skipped }, { "head", head }, { "setup", setup } };
	}

	ReplayState ReplayState::FromJson(const Json& json)
	{
		ReplayState state;
		if (!json.is_object())
			return state;
		state.originalBranch = json.value("originalBranch", std::string());
		state.originalHead = json.value("originalHead", std::string());
		state.backupBranch = json.value("backupBranch", std::string());
		state.backupVerified = json.value("backupVerified", false);
		state.base = json.value("base", std::string());
		state.newBranch = json.value("newBranch", std::string());
		state.started = json.value("started", false);
		state.picks = StringList(json.value("picks", Json::array()));
		state.pickSubjects = StringList(json.value("pickSubjects", Json::array()));
		for (const Json& files : json.value("pickFiles", Json::array()))
			state.pickFiles.push_back(StringList(files));
		for (const Json& group : json.value("groups", Json::array()))
			state.groups.push_back(group.is_number_integer() ? group.get<int>() : 0);
		state.picked = json.value("picked", static_cast<std::size_t>(0));
		state.groupEnd = json.value("groupEnd", static_cast<std::size_t>(0));
		state.skipped = StringList(json.value("skipped", Json::array()));
		state.head = json.value("head", std::string());
		state.setup = json.value("setup", Json::object());
		state.pickSubjects.resize(state.picks.size());
		state.pickFiles.resize(state.picks.size());
		state.groups.resize(state.picks.size(), 0);
		return state;
	}

	// ---- the replay -------------------------------------------------------------------------------------------------

	BranchReplay::BranchReplay(std::filesystem::path root, ReplaySetup setup)
		: root(std::move(root))
		, setup(std::move(setup))
	{
		Load();
		// Without a setup file the main branch is found: the remote's HEAD, else main, master or develop on the remote.
		if (this->setup.source.empty() && !this->root.empty() && Value({ "rev-parse", "--verify", "--quiet", Upstream() + "^{commit}" }).empty())
		{
			std::vector<std::string> names;
			const std::string remoteHead = Value({ "symbolic-ref", "--quiet", "--short", "refs/remotes/" + this->setup.remote + "/HEAD" });
			if (remoteHead.rfind(this->setup.remote + "/", 0) == 0)
				names.push_back(remoteHead.substr(this->setup.remote.size() + 1));
			names.insert(names.end(), { "main", "master", "develop" });
			for (const std::string& name : names)
				if (BranchNameProblem(name).empty() && !Value({ "rev-parse", "--verify", "--quiet", this->setup.remote + "/" + name + "^{commit}" }).empty())
				{
					this->setup.mainBranch = name;
					break;
				}
		}
	}

	ProcessResult BranchReplay::RunGit(const std::vector<std::string>& arguments, std::chrono::seconds timeout) const
	{
		// No pager, no prompts and paths as they are: git must never wait for a person, and the output stays readable.
		std::vector<std::string> full = { "-c", "core.pager=", "-c", "credential.interactive=never", "-c", "core.quotepath=false",
			"-c", "advice.detachedHead=false" };
		full.insert(full.end(), arguments.begin(), arguments.end());
		// Through the repository's service: at most three git processes at a time, a command that may move a ref
		// clears what the service kept. The person drives a replay, so it runs first.
		GitRequest request;
		request.args = std::move(full);
		request.timeout = timeout;
		request.environment = kEnglish;
		return GitServiceFor(root)->Execute(std::move(request), GitPriority::Interactive);
	}

	ReplayCommand BranchReplay::Git(const std::vector<std::string>& arguments, std::chrono::seconds timeout) const
	{
		const ProcessResult run = RunGit(arguments, timeout);
		ReplayCommand command;
		command.arguments = arguments;
		command.exitCode = run.exitCode;
		command.ok = run.Succeeded();
		std::string output = run.output;
		if (!run.errors.empty())
			output += (output.empty() || output.back() == '\n' ? "" : "\n") + run.errors;
		if (run.timedOut)
			output += "\n(stopped: it took longer than " + std::to_string(timeout.count()) + " s)";
		while (!output.empty() && std::isspace(static_cast<unsigned char>(output.back())))
			output.pop_back();   // only the end: a status line starts with a space
		command.output = HideCredentials(output);   // a remote's address may carry a token
		return command;
	}

	ReplayCommand BranchReplay::Run(ReplayResult& result, const std::vector<std::string>& arguments, std::chrono::seconds timeout) const
	{
		ReplayCommand command = Git(arguments, timeout);
		result.commands.push_back(command);
		return command;
	}

	std::string BranchReplay::Value(const std::vector<std::string>& arguments) const
	{
		const ProcessResult run = RunGit(arguments, std::chrono::seconds(60));
		return run.Succeeded() ? Trim(run.output) : std::string();
	}

	std::string BranchReplay::CurrentBranch() const
	{
		return Value({ "symbolic-ref", "--quiet", "--short", "HEAD" });
	}

	std::string BranchReplay::BackupNameFor(const ReplaySetup& setup, const std::string& branch)
	{
		return Replace(Replace(setup.backupPattern, "<branch>", branch), "<date>", Today());
	}

	std::string BranchReplay::NewBranchFor(const ReplaySetup& setup, const std::string& branch)
	{
		return Replace(Replace(setup.newBranchPattern, "<branch>", branch), "<date>", Today());
	}

	std::string BranchReplay::SuggestedBackupName(const std::string& branch) const
	{
		return BackupNameFor(setup, branch);
	}

	std::string BranchReplay::SuggestedNewBranch(const std::string& branch) const
	{
		return NewBranchFor(setup, branch);
	}

	std::filesystem::path BranchReplay::StateFile() const
	{
		const std::string gitFolder = Value({ "rev-parse", "--absolute-git-dir" });
		return gitFolder.empty() ? std::filesystem::path() : (std::filesystem::path(gitFolder) / kStateFile);
	}

	void BranchReplay::Load()
	{
		const std::filesystem::path file = StateFile();
		std::error_code error;
		if (file.empty() || !std::filesystem::exists(file, error))
			return;
		state = ReplayState::FromJson(Json::parse(ReadFile(file), nullptr, false));
		if (state.Active() && state.setup.is_object() && !state.setup.empty())
		{
			// The setup as it was at the backup: a replay.json changed mid-replay does not change this one.
			std::string problem;
			const std::string source = state.setup.value("source", std::string("the backup"));
			setup = ReplaySetupFromJson(state.setup, problem);
			setup.source = source;
		}
	}

	bool BranchReplay::Save() const
	{
		// Written next to it and moved over it, so a crash never leaves half a state.
		const std::filesystem::path file = StateFile();
		if (file.empty())
			return false;
		std::filesystem::path temporary = file;
		temporary += ".tmp";
		{
			std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
			stream << state.ToJson().dump(2, ' ', false, Json::error_handler_t::replace) << "\n";
			stream.flush();
			if (!stream.good())
				return false;
		}
		std::error_code error;
		std::filesystem::rename(temporary, file, error);
		return !error;
	}

	void BranchReplay::Forget()
	{
		state = ReplayState();
		std::error_code error;
		if (const std::filesystem::path file = StateFile(); !file.empty())
			std::filesystem::remove(file, error);
	}

	std::vector<std::string> BranchReplay::Unmerged() const
	{
		std::vector<std::string> files;
		for (const std::string& line : Lines(Value({ "diff", "--name-only", "--diff-filter=U" })))
			if (!line.empty())
				files.push_back(line);
		return files;
	}

	bool BranchReplay::PickInProgress() const
	{
		return !Value({ "rev-parse", "--verify", "--quiet", "CHERRY_PICK_HEAD" }).empty();
	}

	std::string BranchReplay::ConflictCommit() const
	{
		return Value({ "rev-parse", "--verify", "--quiet", "CHERRY_PICK_HEAD" });
	}

	std::set<int> BranchReplay::Stages(const std::string& path) const
	{
		// git ls-files -u: "<mode> <hash> <stage>\t<path>"; 1 the base, 2 ours (the new branch), 3 theirs (the commit picked).
		std::set<int> stages;
		for (const std::string& line : Lines(Value({ "ls-files", "-u", "--", path })))
		{
			const std::size_t tab = line.find('\t');
			if (tab != std::string::npos && tab >= 2)
				stages.insert(line[tab - 1] - '0');
		}
		return stages;
	}

	bool BranchReplay::OnDisk(const std::string& path) const
	{
		std::error_code error;
		return std::filesystem::exists(root / Utf8Path(path), error);
	}

	std::string BranchReplay::HeadProblem(const std::string& branch, const std::string& head) const
	{
		const std::string current = CurrentBranch();
		if (current != branch)
			return ("The branch checked out is " + (current.empty() ? std::string("none (detached)") : current) + ", not " + branch +
				": check out " + branch + " again, or abort");
		if (!head.empty() && Value({ "rev-parse", "HEAD" }) != head)
			return (branch + " moved since the replay recorded it (a commit, a reset or another tool): abort, or check what changed");
		return std::string();
	}

	ReplayResult BranchReplay::Check(const std::string& expectedBranch)
	{
		ReplayResult result;
		result.step = ReplayStep::Check;
		const ReplayCommand top = Run(result, { "rev-parse", "--show-toplevel" });
		if (!top.ok)
		{
			result.problem = "Not a git repository: " + root.generic_string();
			return result;
		}
		const ReplayCommand remote = Run(result, { "remote", "get-url", setup.remote });
		if (!remote.ok)
		{
			result.problem = "This repository has no remote called " + setup.remote;
			return result;
		}
		if (Value({ "rev-parse", "--is-shallow-repository" }) == "true")
		{
			result.problem = "This clone is shallow (made with --depth): its history is cut, so the own commits cannot be told apart. "
				"Run git fetch --unshallow first";
			return result;
		}
		if (state.Active())
		{
			result.ok = true;
			result.summary = "A replay of " + state.originalBranch + " is under way" + (state.started ? " on " + state.newBranch : std::string()) +
				"; the backup is " + state.backupBranch;
			return result;
		}
		const ReplayCommand branch = Run(result, { "symbolic-ref", "--quiet", "--short", "HEAD" });
		const std::string name = Trim(branch.output);
		if (!branch.ok || name.empty())
		{
			result.problem = "No branch is checked out (HEAD is detached): check out your branch first";
			return result;
		}
		if (name == setup.mainBranch)
		{
			result.problem = "You are on " + setup.mainBranch + ": check out the branch to replay first";
			return result;
		}
		if (!expectedBranch.empty() && expectedBranch != name)
		{
			result.problem = "The branch checked out is " + name + ", not " + expectedBranch;
			return result;
		}
		for (const char* busy : { "CHERRY_PICK_HEAD", "MERGE_HEAD", "REVERT_HEAD" })
			if (!Value({ "rev-parse", "--verify", "--quiet", busy }).empty())
			{
				result.problem = std::string("A ") + (busy[0] == 'C' ? "cherry-pick" : busy[0] == 'M' ? "merge" : "revert") + " is half done: finish or abort it first";
				return result;
			}
		const std::string gitFolder = Value({ "rev-parse", "--absolute-git-dir" });
		std::error_code error;
		if (std::filesystem::exists(std::filesystem::path(gitFolder) / "rebase-merge", error) || std::filesystem::exists(std::filesystem::path(gitFolder) / "rebase-apply", error))
		{
			result.problem = "A rebase is half done: finish or abort it first";
			return result;
		}
		const ReplayCommand status = Run(result, { "status", "--porcelain=v1" });
		std::vector<std::string> changed;
		int untracked = 0;
		for (const std::string& line : Lines(status.output))
		{
			if (line.size() < 4)
				continue;
			if (StartsWith(line, "??"))
				++untracked;
			else
				changed.push_back(line.substr(3));
		}
		if (!changed.empty())
		{
			std::string list;
			for (std::size_t index = 0; index < changed.size() && index < 5; ++index)
				list += (index > 0 ? ", " : "") + changed[index];
			result.problem = "Uncommitted changes in " + std::to_string(changed.size()) + (changed.size() == 1 ? " file" : " files") + " (" + list +
				"): commit or stash them first";
			return result;
		}
		if (untracked > 0)
			result.notes.push_back(std::to_string(untracked) + " untracked " + (untracked == 1 ? "file stays" : "files stay") + " as they are");
		result.ok = true;
		result.summary = "On " + name + " in " + Trim(top.output) + ", remote " + setup.remote + " (" + Trim(remote.output) + "), nothing uncommitted";
		return result;
	}

	ReplayResult BranchReplay::Fetch()
	{
		ReplayResult result;
		result.step = ReplayStep::Fetch;
		// The same fetch as the Git place's: the person's own git and credential manager, stopped by a cancel.
		const GitFetchResult fetched = FetchRemote(root, setup.remote, cancelled);
		ReplayCommand command;
		command.arguments = { "fetch", setup.remote };
		command.output = HideCredentials(fetched.output);
		command.ok = fetched.ok;
		command.exitCode = fetched.ok ? 0 : 1;
		result.commands.push_back(command);
		if (!fetched.ok)
		{
			result.problem = fetched.cancelled ? "The fetch was stopped" : "git fetch: " + fetched.message;
			return result;
		}
		const std::string upstream = Value({ "rev-parse", "--verify", "--quiet", Upstream() + "^{commit}" });
		if (upstream.empty())
		{
			result.problem = "There is no " + Upstream() + " after the fetch: check the main branch's name in the setup";
			return result;
		}
		result.ok = true;
		const std::string tip = state.Active() ? state.originalHead : "HEAD";
		const std::string behind = Value({ "rev-list", "--count", tip + ".." + upstream });
		result.summary = Upstream() + " is at " + Short(upstream) + (behind.empty() ? std::string() : "; your branch is " + behind + " commits behind it");
		return result;
	}

	ReplayResult BranchReplay::Backup(const std::string& requested)
	{
		ReplayResult result;
		result.step = ReplayStep::Backup;
		if (state.Active() && state.backupVerified)
		{
			result.ok = true;
			result.summary = "The backup " + state.backupBranch + " is at " + Short(state.originalHead) + " already";
			return result;
		}
		const std::string branch = CurrentBranch();
		if (branch.empty() || branch == setup.mainBranch)
		{
			result.problem = "Check out the branch to replay first";
			return result;
		}
		std::string name = requested.empty() ? SuggestedBackupName(branch) : requested;
		if (const std::string problem = BranchNameProblem(name); !problem.empty())
		{
			result.problem = problem;
			return result;
		}
		if (!Run(result, { "check-ref-format", "--branch", name }).ok)
		{
			result.problem = "Not a valid branch name: " + name;
			return result;
		}
		if (!Value({ "rev-parse", "--verify", "--quiet", "refs/heads/" + name }).empty())
		{
			if (!requested.empty())
			{
				result.problem = "A branch called " + name + " is there already: pick another backup name";
				return result;
			}
			const std::string stem = name;
			for (int number = 2; !Value({ "rev-parse", "--verify", "--quiet", "refs/heads/" + name }).empty(); ++number)
				name = stem + "-" + std::to_string(number);
		}
		const std::string head = Value({ "rev-parse", "HEAD" });
		if (!Run(result, { "branch", name }).ok)
		{
			result.problem = "git branch failed: " + result.commands.back().output.substr(0, 300);
			return result;
		}
		// The two hashes side by side: the backup is only trusted once it points where the branch does.
		const ReplayCommand compared = Run(result, { "rev-parse", branch, name });
		const std::vector<std::string> hashes = Lines(compared.output);
		if (!compared.ok || hashes.size() != 2 || hashes[0] != head || hashes[1] != head)
		{
			result.problem = "The backup " + name + " does not point at " + branch + "'s commit; nothing else was done";
			return result;
		}
		state = ReplayState();
		state.originalBranch = branch;
		state.originalHead = head;
		state.backupBranch = name;
		state.backupVerified = true;
		state.setup = ReplaySetupToJson(setup);
		state.setup["source"] = setup.source.empty() ? std::string("the defaults") : setup.source;
		Save();
		result.ok = true;
		result.summary = "Backup " + name + " made at " + Short(head) + ", the same commit as " + branch;
		return result;
	}

	ReplayResult BranchReplay::List(std::vector<ReplayCommit>& commits)
	{
		ReplayResult result;
		result.step = ReplayStep::List;
		commits.clear();
		const std::string tip = state.Active() ? state.originalHead : Value({ "rev-parse", "HEAD" });
		const std::string tipName = state.Active() ? state.originalBranch : CurrentBranch();
		if (tip.empty())
		{
			result.problem = "No commit to start from";
			return result;
		}
		const std::string upstream = Value({ "rev-parse", "--verify", "--quiet", Upstream() + "^{commit}" });
		if (upstream.empty())
		{
			result.problem = "There is no " + Upstream() + " yet: fetch first";
			return result;
		}
		const std::string range = Upstream() + ".." + (tipName.empty() ? tip : tipName);
		Run(result, { "log", "--first-parent", "--no-merges", "--oneline", range });
		// One call for every commit with its message and files: the files follow the \x1d after the message.
		const ReplayCommand log = Git({ "log", "--first-parent", "--no-merges", "--reverse", "--name-only", "--format=%x1e%H%x1f%h%x1f%s%x1f%b%x1d",
			Upstream() + ".." + tip, "--" });
		if (!log.ok)
		{
			result.problem = "git log failed: " + log.output.substr(0, 300);
			return result;
		}
		std::map<std::string, std::string> bodies;
		for (const std::string& record : Split(log.output, '\x1e'))
		{
			const std::size_t namesAt = record.find('\x1d');
			const std::vector<std::string> fields = Split(record.substr(0, namesAt), '\x1f');
			if (fields.size() < 3 || Trim(fields[0]).empty())
				continue;
			ReplayCommit commit;
			commit.hash = Trim(fields[0]);
			commit.shortHash = fields[1];
			commit.subject = fields[2];
			bodies[commit.hash] = fields.size() > 3 ? fields[3] : std::string();
			if (namesAt != std::string::npos)
				for (const std::string& file : Lines(record.substr(namesAt + 1)))
					if (!Trim(file).empty())
						commit.files.push_back(Trim(file));
			commits.push_back(commit);
		}

		// Certain: the same patch as a commit on the main branch (git cherry marks those with '-').
		const ReplayCommand cherry = Run(result, { "cherry", "-v", Upstream(), tip });
		for (const std::string& line : Lines(cherry.output))
			if (line.size() > 2 && line[0] == '-')
			{
				const std::string hash = Split(line.substr(2), ' ')[0];
				for (ReplayCommit& commit : commits)
					if (commit.hash == hash)
					{
						commit.reason = SkipReason::InMaster;
						commit.because = "the same change is in " + Upstream();
						commit.skip = true;
					}
			}

		// A commit and its revert: both can go. Newest first and each commit in one pair at most, so in a chain A, revert A,
		// revert of that revert, the last two cancel out and A stays.
		static const std::regex reverts(R"(This reverts commit ([0-9a-f]{7,40}))");
		for (auto revert = commits.rbegin(); revert != commits.rend(); ++revert)
		{
			std::smatch match;
			const std::string& body = bodies[revert->hash];
			if (revert->reason != SkipReason::None || !std::regex_search(body, match, reverts))
				continue;
			const std::string reverted = match[1].str();
			for (ReplayCommit& original : commits)
				if (&original != &*revert && StartsWith(original.hash, reverted) && original.reason == SkipReason::None)
				{
					original.reason = SkipReason::RevertPair;
					original.because = "reverted by " + revert->shortHash + " " + revert->subject;
					original.skip = true;
					revert->reason = SkipReason::RevertPair;
					revert->because = "reverts " + original.shortHash + " " + original.subject;
					revert->skip = true;
					break;
				}
		}

		// Maybe: the same subject as a main branch commit (or a line of a squash commit's message), or the same files and
		// most of the same changed lines. The person checks those.
		const std::string mergeBase = Value({ "merge-base", upstream, tip });
		if (mergeBase.empty())
		{
			result.problem = "The branch and " + Upstream() + " share no history (or the clone is shallow): there is nothing to replay onto";
			return result;
		}
		const std::string merges = Value({ "rev-list", "--merges", "--count", upstream + ".." + tip, "--" });
		if (!merges.empty() && merges != "0")
			result.notes.push_back("The branch has " + merges + " merge " + (merges == "1" ? "commit" : "commits") + ": commits that came in through them "
				"are not replayed, so the new branch cannot be started. Rebase or merge instead.");
		if (!mergeBase.empty())
		{
			struct MasterCommit
			{
				std::string hash;
				std::string shortHash;
				std::string subject;
				std::set<std::string> subjects;   // its own and those a squash listed in its message
			};
			std::vector<MasterCommit> masters;
			const ReplayCommand master = Git({ "log", "--no-merges", "--format=%H%x1f%h%x1f%s%x1f%b%x1e", mergeBase + ".." + upstream, "--" });
			for (const std::string& record : Split(master.output, '\x1e'))
			{
				const std::vector<std::string> fields = Split(Trim(record), '\x1f');
				if (fields.size() < 3 || fields[0].empty())
					continue;
				MasterCommit entry{ fields[0], fields[1], fields[2], { NormalSubject(fields[2]) } };
				if (fields.size() > 3)
					for (std::string line : Lines(fields[3]))
					{
						line = Trim(line);
						if (StartsWith(line, "* ") || StartsWith(line, "- "))
							line = line.substr(2);
						if (line.size() >= 8)
							entry.subjects.insert(NormalSubject(line));
					}
				masters.push_back(entry);
			}
			// The changed lines of commits, read many at a time: one `git show` for a whole group instead of one per commit.
			std::map<std::string, std::set<std::string>> masterLines;
			const auto fetchLines = [&](const std::vector<std::string>& hashes)
			{
				std::vector<std::string> arguments = { "show", "--format=%x1e%H", "--unified=0", "--no-color" };
				arguments.insert(arguments.end(), hashes.begin(), hashes.end());
				arguments.push_back("--");
				const ProcessResult shown = RunGit(arguments, std::chrono::seconds(60));
				for (const std::string& record : Split(shown.Succeeded() ? shown.output : std::string(), '\x1e'))
				{
					const std::size_t end = record.find('\n');
					const std::string hash = Trim(record.substr(0, end));
					if (hash.empty())
						continue;
					masterLines[hash] = ChangedLines(end == std::string::npos ? std::string() : record.substr(end + 1));
				}
				for (const std::string& hash : hashes)
					if (masterLines.count(hash) == 0)
						masterLines[hash] = ChangedLines(Value({ "show", "--format=", "--unified=0", "--no-color", hash }));   // as before, when the group failed
			};
			const auto LinesOf = [&](const std::string& hash) -> const std::set<std::string>&
			{
				if (masterLines.count(hash) == 0)
					fetchLines({ hash });
				return masterLines[hash];
			};
			{
				// Our own commits that will be compared are all needed: read them together, 100 to a command.
				std::vector<std::string> wanted;
				for (const ReplayCommit& commit : commits)
					if (commit.reason == SkipReason::None && !commit.files.empty())
						wanted.push_back(commit.hash);
				for (std::size_t from = 0; wanted.size() > 1 && from < wanted.size(); from += 100)
					fetchLines(std::vector<std::string>(wanted.begin() + static_cast<std::ptrdiff_t>(from),
						wanted.begin() + static_cast<std::ptrdiff_t>((std::min)(from + 100, wanted.size()))));
			}
			for (ReplayCommit& commit : commits)
			{
				if (commit.reason != SkipReason::None)
					continue;
				const std::string subject = NormalSubject(commit.subject);
				for (const MasterCommit& entry : masters)
					if (subject.size() >= 8 && entry.subjects.count(subject) != 0)
					{
						commit.reason = SkipReason::MaybeSquashed;
						commit.because = "same subject as " + entry.shortHash + " " + entry.subject;
						break;
					}
				if (commit.reason != SkipReason::None || commit.files.empty())
					continue;
				const std::set<std::string> own = LinesOf(commit.hash);
				if (own.empty())
					continue;
				std::vector<std::string> touching = { "log", "--no-merges", "--format=%H", mergeBase + ".." + upstream, "--" };
				touching.insert(touching.end(), commit.files.begin(), commit.files.end());
				int looked = 0;
				const std::vector<std::string> touchingHashes = Lines(Value(touching));
				{
					std::vector<std::string> missing;
					for (const std::string& hash : touchingHashes)
					{
						if (hash.empty() || missing.size() >= 30)
							break;
						if (masterLines.count(hash) == 0)
							missing.push_back(hash);
					}
					if (missing.size() > 1)
						fetchLines(missing);
				}
				for (const std::string& hash : touchingHashes)
				{
					if (hash.empty() || ++looked > 30)
						break;
					const std::set<std::string>& theirs = LinesOf(hash);
					std::size_t shared = 0;
					for (const std::string& line : own)
						shared += theirs.count(line);
					const int percent = static_cast<int>(shared * 100 / own.size());
					if (percent >= 60)
					{
						const auto found = std::find_if(masters.begin(), masters.end(), [&hash](const MasterCommit& entry) { return entry.hash == hash; });
						commit.reason = SkipReason::MaybeSquashed;
						commit.because = "same files and " + std::to_string(percent) + "% of the same lines as " + Short(hash) +
							(found != masters.end() ? " " + found->subject : std::string());
						break;
					}
				}
			}
		}

		// Groups: consecutive commits to pick that touch the same files go together.
		int group = 0;
		const ReplayCommit* previous = nullptr;
		for (ReplayCommit& commit : commits)
		{
			if (commit.skip)
			{
				commit.group = 0;
				continue;
			}
			if (previous == nullptr || !Overlaps(previous->files, commit.files))
				++group;
			commit.group = group;
			previous = &commit;
		}
		int skipped = 0;
		for (const ReplayCommit& commit : commits)
			skipped += commit.skip ? 1 : 0;
		result.ok = true;
		result.summary = std::to_string(commits.size()) + " own commits on " + (tipName.empty() ? Short(tip) : tipName) + "; " + std::to_string(skipped) +
			" suggested to skip, " + std::to_string(group) + (group == 1 ? " group" : " groups") + " to pick";
		return result;
	}

	ReplayResult BranchReplay::Start(const std::vector<ReplayCommit>& choice, const std::string& requested)
	{
		ReplayResult result;
		result.step = ReplayStep::Start;
		if (!state.Active() || !state.backupVerified)
		{
			result.problem = "Make and verify the backup first";
			return result;
		}
		if (state.started)
		{
			result.problem = "The new branch " + state.newBranch + " is made already";
			return result;
		}
		if (const std::string problem = HeadProblem(state.originalBranch, state.originalHead); !problem.empty())
		{
			result.problem = problem;
			return result;
		}
		const ReplayCommand status = Run(result, { "status", "--porcelain=v1", "--untracked-files=no" });
		if (!Trim(status.output).empty())
		{
			result.problem = "Uncommitted changes appeared: commit or stash them first";
			return result;
		}
		const std::string upstream = Value({ "rev-parse", "--verify", "--quiet", Upstream() + "^{commit}" });
		if (upstream.empty())
		{
			result.problem = "There is no " + Upstream() + ": fetch first";
			return result;
		}
		// Merge commits bring in commits the first-parent list does not show: replaying would lose them.
		const std::string merges = Value({ "rev-list", "--merges", "--count", upstream + ".." + state.originalHead, "--" });
		if (!merges.empty() && merges != "0")
		{
			result.problem = "The branch has " + merges + " merge " + (merges == "1" ? "commit" : "commits") +
				": the commits they brought in would not be replayed. Rebase or merge instead";
			return result;
		}
		const std::string name = requested.empty() ? SuggestedNewBranch(state.originalBranch) : requested;
		if (const std::string problem = BranchNameProblem(name); !problem.empty())
		{
			result.problem = problem;
			return result;
		}
		if (!Run(result, { "check-ref-format", "--branch", name }).ok)
		{
			result.problem = "Not a valid branch name: " + name;
			return result;
		}
		if (!Value({ "rev-parse", "--verify", "--quiet", "refs/heads/" + name }).empty())
		{
			result.problem = "A branch called " + name + " is there already: pick another name";
			return result;
		}
		state.picks.clear();
		state.pickSubjects.clear();
		state.pickFiles.clear();
		state.groups.clear();
		state.skipped.clear();
		int group = 0;
		const std::vector<std::string>* previous = nullptr;
		for (const ReplayCommit& commit : choice)
		{
			if (commit.skip)
			{
				state.skipped.push_back(commit.hash);
				continue;
			}
			if (previous == nullptr || !Overlaps(*previous, commit.files))
				++group;
			state.picks.push_back(commit.hash);
			state.pickSubjects.push_back(commit.subject);
			state.pickFiles.push_back(commit.files);
			state.groups.push_back(group);
			previous = &state.pickFiles.back();
		}
		const ReplayCommand made = Run(result, { "checkout", "-b", name, upstream });
		if (!made.ok)
		{
			result.problem = "git checkout -b failed: " + made.output.substr(0, 300);
			return result;
		}
		state.started = true;
		state.newBranch = name;
		state.base = upstream;
		state.head = upstream;
		state.picked = 0;
		state.groupEnd = 0;
		Save();
		const ReplayCommand compared = Run(result, { "rev-parse", "HEAD", Upstream() });
		const std::vector<std::string> hashes = Lines(compared.output);
		if (!compared.ok || hashes.size() != 2 || hashes[0] != hashes[1])
		{
			result.problem = "HEAD is not at " + Upstream() + " after making " + name + ": abort to go back";
			return result;
		}
		result.ok = true;
		result.summary = "On " + name + " at " + Upstream() + " (" + Short(upstream) + "); " + std::to_string(state.picks.size()) + " commits to pick in " +
			std::to_string(group) + (group == 1 ? " group" : " groups") + ", " + std::to_string(state.skipped.size()) + " skipped";
		return result;
	}

	bool BranchReplay::WasEmptyPick(const ReplayCommand&) const
	{
		// Told from the repository, not from git's words: no file in conflict and nothing staged.
		return (Unmerged().empty() && Git({ "diff", "--cached", "--quiet" }).ok);
	}

	ReplayResult BranchReplay::PickFrom(ReplayResult result, const ReplayCommand& first)
	{
		ReplayCommand run = first;
		for (int round = 0; round < 1000; ++round)
		{
			if (run.ok)
			{
				state.picked = state.groupEnd;
				state.head = Value({ "rev-parse", "HEAD" });
				Save();
				result.ok = true;
				result.conflict = false;
				result.problem.clear();
				result.summary = "Picked " + std::to_string(state.picked) + " of " + std::to_string(state.picks.size()) + " commits";
				return result;
			}
			if (!PickInProgress())
			{
				result.problem = "git cherry-pick failed: " + run.output.substr(0, 400);
				return result;
			}
			const std::string stopped = ConflictCommit();
			const auto at = std::find(state.picks.begin(), state.picks.end(), stopped);
			if (at != state.picks.end())
				state.picked = static_cast<std::size_t>(at - state.picks.begin());
			const std::string label = Short(stopped) + (at != state.picks.end() ? " " + state.pickSubjects[state.picked] : std::string());
			if (WasEmptyPick(run))
			{
				// Nothing of it is left to apply (the main branch has it already): skipping it changes nothing.
				result.notes.push_back(label + ": nothing left to apply, skipped");
				std::vector<std::string> skip = kDiff3;
				skip.insert(skip.end(), { "cherry-pick", "--skip" });
				run = Run(result, skip);
				continue;
			}
			Save();
			const std::size_t files = Unmerged().size();
			result.conflict = true;
			result.problem = "Conflict in " + std::to_string(files) + (files == 1 ? " file" : " files") + " while picking " + label;
			result.summary = "Waiting for you: resolve the conflicts, then continue (or abort to go back)";
			return result;
		}
		result.problem = "Too many empty picks in a row";
		return result;
	}

	ReplayResult BranchReplay::PickNextGroup()
	{
		ReplayResult result;
		result.step = ReplayStep::Pick;
		if (!state.started)
		{
			result.problem = "Start the new branch first";
			return result;
		}
		if (PickInProgress())
		{
			result.problem = "A pick waits for its conflicts: resolve them and continue, or abort";
			result.conflict = true;
			return result;
		}
		if (const std::string problem = HeadProblem(state.newBranch, state.head); !problem.empty())
		{
			result.problem = problem;
			return result;
		}
		if (state.picked >= state.picks.size())
		{
			result.ok = true;
			result.summary = "Every commit is picked";
			return result;
		}
		const int group = state.groups[state.picked];
		std::size_t end = state.picked;
		while (end < state.picks.size() && state.groups[end] == group)
			++end;
		state.groupEnd = end;
		Save();
		std::vector<std::string> arguments = kDiff3;
		arguments.push_back("cherry-pick");
		arguments.insert(arguments.end(), state.picks.begin() + static_cast<std::ptrdiff_t>(state.picked), state.picks.begin() + static_cast<std::ptrdiff_t>(end));
		const ReplayCommand run = Run(result, arguments);
		return PickFrom(result, run);
	}

	ReplayResult BranchReplay::PickAll()
	{
		ReplayResult all;
		all.step = ReplayStep::Pick;
		for (int round = 0; round < 10000; ++round)
		{
			ReplayResult next = PickNextGroup();
			all.commands.insert(all.commands.end(), next.commands.begin(), next.commands.end());
			all.notes.insert(all.notes.end(), next.notes.begin(), next.notes.end());
			all.ok = next.ok;
			all.summary = next.summary;
			all.problem = next.problem;
			all.conflict = next.conflict;
			if (!next.ok || state.Done())
				break;
			if (cancelled && cancelled())
			{
				all.ok = false;
				all.problem = "Stopped after " + std::to_string(state.picked) + " of " + std::to_string(state.picks.size()) + " picks; pick the rest when you like";
				break;
			}
		}
		return all;
	}

	std::vector<ConflictFile> BranchReplay::Conflicts() const
	{
		std::vector<ConflictFile> files;
		for (const std::string& path : Unmerged())
		{
			ConflictFile file;
			file.path = path;
			file.rule = ConflictRuleFor(setup, path);
			// Deleted is what git's stages say (one side has no version), never a guess from the disk.
			const std::set<int> stages = Stages(path);
			file.deleted = stages.count(2) == 0 || stages.count(3) == 0;
			if (!OnDisk(path))
			{
				files.push_back(file);
				continue;
			}
			int part = 0;   // 0 outside, 1 ours, 2 base, 3 theirs
			ConflictHunk hunk;
			int number = 0;
			for (const std::string& line : Lines(ReadFile(root / Utf8Path(path))))
			{
				++number;
				if (part == 0 && IsMarker(line, '<'))
				{
					hunk = ConflictHunk();
					hunk.line = number;
					part = 1;
					continue;
				}
				if (part == 1 && IsMarker(line, '|'))
				{
					part = 2;
					continue;
				}
				if ((part == 1 || part == 2) && IsMarker(line, '='))
				{
					part = 3;
					continue;
				}
				if (part == 3 && IsMarker(line, '>'))
				{
					file.hunks.push_back(hunk);
					part = 0;
					continue;
				}
				if (part == 1)
					hunk.ours += line + "\n";
				else if (part == 2)
					hunk.base += line + "\n";
				else if (part == 3)
					hunk.theirs += line + "\n";
			}
			file.markersLeft = !file.hunks.empty();
			files.push_back(file);
		}
		return files;
	}

	ReplayResult BranchReplay::Resolve(const std::string& path, ConflictChoice choice)
	{
		ReplayResult result;
		result.step = ReplayStep::Pick;
		const std::vector<std::string> unmerged = Unmerged();
		if (std::find(unmerged.begin(), unmerged.end(), path) == unmerged.end())
		{
			result.problem = path + " has no conflict";
			return result;
		}
		if (choice == ConflictChoice::Both)
		{
			// Each conflicted region becomes the main branch's lines followed by mine, byte for byte: the line ends (LF or
			// CRLF) and whether the file ends with a newline stay as they were. Not marked resolved: the person checks the order.
			const std::filesystem::path file = root / Utf8Path(path);
			const std::string text = ReadFile(file);
			std::string kept;
			int part = 0;
			int regions = 0;
			std::size_t start = 0;
			while (start < text.size())
			{
				std::size_t end = text.find('\n', start);
				end = end == std::string::npos ? text.size() : end + 1;
				const std::string raw = text.substr(start, end - start);
				std::string line = raw;
				while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
					line.pop_back();
				start = end;
				if (part == 0 && IsMarker(line, '<'))
				{
					part = 1;
					++regions;
					continue;
				}
				if (part == 1 && IsMarker(line, '|'))
				{
					part = 2;
					continue;
				}
				if ((part == 1 || part == 2) && IsMarker(line, '='))
				{
					part = 3;
					continue;
				}
				if (part == 3 && IsMarker(line, '>'))
				{
					part = 0;
					continue;
				}
				if (part != 2)
					kept += raw;
			}
			if (regions == 0 || part != 0)
			{
				result.problem = path + (regions == 0 ? " has no conflict markers to keep both sides of" : " has a conflict region that does not end");
				return result;
			}
			std::ofstream stream(file, std::ios::binary | std::ios::trunc);
			stream << kept;
			stream.flush();
			if (!stream.good())
			{
				result.problem = "Could not write " + path;
				return result;
			}
			result.ok = true;
			result.summary = "Kept both sides of " + path + " in " + std::to_string(regions) + (regions == 1 ? " place" : " places") +
				" (master first): check the order, then mark it resolved";
			return result;
		}
		const bool master = choice == ConflictChoice::Master;
		const std::set<int> stages = Stages(path);
		const bool sideHasIt = stages.count(master ? 2 : 3) != 0;
		const ReplayCommand run = sideHasIt ? Run(result, { "checkout", master ? "--ours" : "--theirs", "--", path })
											: Run(result, { "rm", "--quiet", "--", path });
		if (!run.ok)
		{
			result.problem = "git failed on " + path + ": " + run.output.substr(0, 300);
			return result;
		}
		result.ok = true;
		result.summary = std::string(sideHasIt ? "Took " : "Deleted ") + path + (sideHasIt ? (master ? " from master" : " from your commit") : (master ? " as master did" : " as your commit did"));
		return result;
	}

	ReplayResult BranchReplay::MarkResolved(const std::string& path, bool anyway)
	{
		ReplayResult result;
		result.step = ReplayStep::Pick;
		const bool exists = OnDisk(path);
		if (exists && !anyway && HasMarkers(ReadFile(root / Utf8Path(path))))
		{
			result.problem = path + " still has conflict markers";
			return result;
		}
		if (!exists)
		{
			// Only a side git says deleted it may leave the index; a file merely not found here (a path this system could not
			// open) is never dropped.
			const std::set<int> stages = Stages(path);
			const bool deletedBySide = !stages.empty() && (stages.count(2) == 0 || stages.count(3) == 0);
			if (!deletedBySide)
			{
				result.problem = path + " is not on the disk although both sides have it: restore it (Keep master or Keep mine) first";
				return result;
			}
		}
		const ReplayCommand run = exists ? Run(result, { "add", "--", path }) : Run(result, { "rm", "--quiet", "--cached", "--ignore-unmatch", "--", path });
		if (!run.ok)
		{
			result.problem = "git failed on " + path + ": " + run.output.substr(0, 300);
			return result;
		}
		result.ok = true;
		result.summary = path + " is resolved";
		return result;
	}

	ReplayResult BranchReplay::ApplyRules()
	{
		ReplayResult result;
		result.step = ReplayStep::Pick;
		int applied = 0;
		for (const ConflictFile& file : Conflicts())
		{
			if (file.rule.empty())
				continue;
			ReplayResult one = Resolve(file.path, file.rule == "master" ? ConflictChoice::Master : ConflictChoice::Mine);
			result.commands.insert(result.commands.end(), one.commands.begin(), one.commands.end());
			if (one.ok)
			{
				one = MarkResolved(file.path);
				result.commands.insert(result.commands.end(), one.commands.begin(), one.commands.end());
			}
			if (!one.ok)
			{
				result.problem = one.problem;
				return result;
			}
			++applied;
			result.notes.push_back(file.path + ": took " + file.rule + " by the setup's rule");
		}
		result.ok = true;
		result.summary = applied == 0 ? "No rule of the setup matches a conflicted file" : "Resolved " + std::to_string(applied) + " files by the setup's rules";
		return result;
	}

	ReplayResult BranchReplay::Continue(bool pickRest)
	{
		ReplayResult result;
		result.step = ReplayStep::Pick;
		if (!state.started)
		{
			result.problem = "No replay is under way";
			return result;
		}
		if (!PickInProgress())
		{
			if (!state.Done() && pickRest)
				return PickAll();
			result.ok = state.Done();
			result.summary = state.Done() ? "Every commit is picked" : "No pick is waiting";
			if (!result.ok)
				result.problem = result.summary;
			return result;
		}
		if (CurrentBranch() != state.newBranch)
		{
			result.problem = "The cherry-pick waiting is not on " + state.newBranch + ": it is not this replay's";
			return result;
		}
		std::vector<std::string> marked;
		for (const std::string& path : Unmerged())
			if (OnDisk(path) && HasMarkers(ReadFile(root / Utf8Path(path))))
				marked.push_back(path);
		if (!marked.empty())
		{
			std::string list;
			for (const std::string& path : marked)
				list += (list.empty() ? "" : ", ") + path;
			result.problem = "Still has conflict markers: " + list;
			result.conflict = true;
			return result;
		}
		for (const std::string& path : Unmerged())
		{
			const ReplayResult one = MarkResolved(path);
			result.commands.insert(result.commands.end(), one.commands.begin(), one.commands.end());
			if (!one.ok)
			{
				result.problem = one.problem;
				result.conflict = true;
				return result;
			}
		}
		std::vector<std::string> arguments = { "-c", "core.editor=true" };
		arguments.insert(arguments.end(), kDiff3.begin(), kDiff3.end());
		arguments.insert(arguments.end(), { "cherry-pick", "--continue" });
		const ReplayCommand run = Run(result, arguments);
		result = PickFrom(result, run);
		if (result.ok && pickRest && !state.Done())
		{
			ReplayResult rest = PickAll();
			rest.commands.insert(rest.commands.begin(), result.commands.begin(), result.commands.end());
			rest.notes.insert(rest.notes.begin(), result.notes.begin(), result.notes.end());
			return rest;
		}
		return result;
	}

	ReplayResult BranchReplay::Abort()
	{
		ReplayResult result;
		result.step = ReplayStep::Pick;
		if (!state.Active())
		{
			// Nothing of ours to undo: a cherry-pick the person started themselves is theirs and stays.
			result.ok = true;
			result.summary = "Nothing to undo";
			return result;
		}
		if (state.started && PickInProgress() && CurrentBranch() == state.newBranch)
			Run(result, { "cherry-pick", "--abort" });
		if (CurrentBranch() != state.originalBranch)
		{
			const ReplayCommand back = Run(result, { "checkout", state.originalBranch });
			if (!back.ok)
			{
				result.problem = "Could not check out " + state.originalBranch + ": " + back.output.substr(0, 300) + ". The backup " + state.backupBranch +
					" is kept; Forget clears the replay once you have sorted it out.";
				return result;
			}
		}
		if (state.started && !state.newBranch.empty() && !Value({ "rev-parse", "--verify", "--quiet", "refs/heads/" + state.newBranch }).empty())
			Run(result, { "branch", "-D", state.newBranch });
		// The backup is what must be intact; the original branch may have moved on since (a commit made meanwhile stays).
		const std::string backupAt = Value({ "rev-parse", "--verify", "--quiet", "refs/heads/" + state.backupBranch });
		if (backupAt != state.originalHead)
		{
			result.problem = "The backup " + state.backupBranch + " is not at " + Short(state.originalHead) + " any more: nothing else was changed. "
				"Forget clears the replay once you have checked your branches.";
			return result;
		}
		const std::string head = Value({ "rev-parse", "HEAD" });
		if (head != state.originalHead)
			result.notes.push_back(state.originalBranch + " is at " + Short(head) + ", not at " + Short(state.originalHead) +
				" where the replay started: it moved meanwhile and was left as it is. The backup has the old commit.");
		result.ok = true;
		result.summary = "Back on " + state.originalBranch + "; the backup " + state.backupBranch + " is kept";
		Forget();
		return result;
	}

	ReplayResult BranchReplay::Verify()
	{
		ReplayResult result;
		result.step = ReplayStep::Verify;
		if (!state.started)
		{
			result.problem = "Nothing replayed yet";
			return result;
		}
		if (PickInProgress() || !state.Done())
		{
			result.problem = "The picks are not finished";
			return result;
		}
		if (const std::string problem = HeadProblem(state.newBranch, state.head); !problem.empty())
		{
			result.problem = problem;
			return result;
		}
		const ReplayCommand status = Run(result, { "status", "--porcelain=v1" });
		std::vector<std::string> changed;
		for (const std::string& line : Lines(status.output))
			if (line.size() > 3 && !StartsWith(line, "??"))
				changed.push_back(line.substr(3));
		if (!changed.empty())
		{
			result.problem = "The working tree has uncommitted changes in " + std::to_string(changed.size()) + " files";
			return result;
		}
		if (!Git({ "merge-base", "--is-ancestor", state.base, "HEAD" }).ok)
		{
			result.problem = "HEAD does not start at the commit the replay started from (" + Short(state.base) + ")";
			return result;
		}
		// Against the commit the new branch started at, not the remote's branch now (it may have moved since).
		Run(result, { "diff", state.base, "--stat" });
		std::set<std::string> own;
		for (std::size_t index = 0; index < state.picks.size(); ++index)
			own.insert(state.pickFiles[index].begin(), state.pickFiles[index].end());
		std::vector<std::string> extra;
		std::size_t differing = 0;
		for (const std::string& file : Lines(Value({ "diff", "--name-only", state.base })))
		{
			if (file.empty())
				continue;
			++differing;
			if (own.count(file) == 0)
				extra.push_back(file);
		}
		const auto list = [](const std::vector<std::string>& files)
		{
			std::string text;
			for (std::size_t index = 0; index < files.size() && index < 6; ++index)
				text += (index > 0 ? ", " : "") + files[index];
			return (text + (files.size() > 6 ? " ..." : ""));
		};
		if (!extra.empty())
		{
			result.problem = "The branch also changes files none of your commits touch: " + list(extra);
			return result;
		}
		// Nothing of the old branch may be missing: a file only the branch changed (master left it alone since the branches
		// parted) must read the same as on the backup. A wrong skip or a commit a merge brought in shows here.
		const std::string parted = Value({ "merge-base", state.base, state.originalHead });
		std::set<std::string> branchFiles;
		for (const std::string& file : Lines(Value({ "diff", "--name-only", parted, state.originalHead, "--" })))
			if (!file.empty())
				branchFiles.insert(file);
		std::vector<std::string> missing;
		for (const std::string& file : branchFiles)
		{
			if (!parted.empty() && !Git({ "diff", "--quiet", parted, state.base, "--", file }).ok)
				continue;   // master changed it too: the content was merged by hand or by git, it may differ
			if (!Git({ "diff", "--quiet", state.originalHead, "HEAD", "--", file }).ok)
				missing.push_back(file);
		}
		if (!missing.empty())
		{
			result.problem = "Some of your old branch's work is not on the new branch (" + list(missing) + "): a skipped commit or a commit a merge "
				"brought in. Compare with the backup " + state.backupBranch;
			return result;
		}
		result.ok = true;
		result.summary = "Clean; " + std::to_string(differing) + (differing == 1 ? " file differs" : " files differ") + " from " + Short(state.base) +
			", all from your commits, and nothing of the old branch is missing. Build and test next.";
		return result;
	}

	ReplayResult BranchReplay::RunConfigured(bool tests, std::chrono::seconds timeout)
	{
		ReplayResult result;
		result.step = ReplayStep::Verify;
		const std::vector<std::string>& command = tests ? setup.testCommand : setup.buildCommand;
		if (command.empty())
		{
			result.problem = std::string("The setup has no ") + (tests ? "test" : "build") + " command";
			return result;
		}
		const std::vector<std::string> arguments(command.begin() + 1, command.end());
		const ProcessResult run = RunProcess(command.front(), arguments, root, std::string(), timeout);
		ReplayCommand ran;
		ran.program = command.front();
		ran.arguments = arguments;
		ran.exitCode = run.exitCode;
		ran.ok = run.Succeeded();
		ran.output = HideCredentials(Trim(run.output + (run.errors.empty() ? std::string() : "\n" + run.errors)));
		if (ran.output.size() > 20000)
			ran.output = "...\n" + ran.output.substr(ran.output.size() - 20000);   // the end says what failed
		result.commands.push_back(ran);
		result.ok = ran.ok;
		if (ran.ok)
			result.summary = std::string(tests ? "Tests" : "Build") + " passed";
		else
			result.problem = std::string(tests ? "Tests" : "Build") + (run.timedOut ? " took too long" : " failed (exit code " + std::to_string(run.exitCode) + ")");
		return result;
	}

	std::string BranchReplay::PushCommand() const
	{
		if (!state.started)
			return std::string();
		ReplayCommand push;
		push.arguments = { "push", "-u", setup.remote, state.newBranch };
		ReplayCommand replace;
		replace.arguments = { "push", "--force-with-lease", setup.remote, state.newBranch + ":" + state.originalBranch };
		return (push.Line() + "\n# or, to replace " + state.originalBranch + " on the server (only when nobody else works on it):\n" + replace.Line());
	}

	std::string ReplayMarkdown(const ReplaySetup& setup, bool withSetup, const std::string& requested)
	{
		const std::string branch = requested.empty() ? "<your-branch>" : requested;
		const ReplaySetup& names = withSetup ? setup : ReplaySetup();
		const std::string upstream = names.Upstream();
		const std::string backup = Replace(Replace(names.backupPattern, "<branch>", branch), "<date>", Today());
		const std::string fresh = Replace(Replace(names.newBranchPattern, "<branch>", branch), "<date>", Today());
		std::ostringstream text;
		text << "# Replay `" << branch << "` onto the latest `" << upstream << "`\n\n";
		text << "Use this when `" << names.mainBranch << "` moved underneath your branch (for example a pull request was squashed into it) and a "
			"plain rebase or merge would replay or conflict on commits that are already there. Your own commits are copied, oldest first, onto a "
			"new branch made from the server's `" << names.mainBranch << "`. Nothing is pushed until every check passes.\n\n";
		text << "Two steps need a person's judgment: **which commits to skip** (step 4) and **how to resolve each conflict** (step 6). "
			"Everything else is mechanical.\n\n";
		text << "## Steps\n\n";
		text << "1. **Check.** Right repository, your branch checked out, nothing uncommitted.\n\n"
			"   ```\n   git rev-parse --show-toplevel\n   git branch --show-current\n   git status\n   ```\n\n"
			"   Stop if `git status` shows changes: commit or stash them first.\n\n";
		text << "2. **Fetch.**\n\n   ```\n   git fetch " << names.remote << "\n   ```\n\n";
		text << "3. **Back up the branch** and compare the hashes; both lines must be the same commit.\n\n"
			"   ```\n   git branch " << backup << "\n   git rev-parse " << branch << " " << backup << "\n   ```\n\n";
		text << "4. **List your own commits and decide what to skip** (judgment).\n\n"
			"   ```\n   git log --first-parent --no-merges --oneline " << upstream << ".." << branch << "\n   git cherry -v " << upstream << " " << branch << "\n   ```\n\n"
			"   - A line starting with `-` in `git cherry` is already in `" << names.mainBranch << "` (the same patch): skip it.\n"
			"   - A commit with the same subject as a `" << names.mainBranch << "` commit, or the same files and nearly the same lines, was maybe squashed "
			"into another pull request: compare them (`git show <hash>`) and skip it when `" << names.mainBranch << "` has the change.\n"
			"   - A commit and the commit that says \"This reverts commit ...\" of it: skip both.\n"
			"   - Keep consecutive commits that touch the same files together as one group.\n\n";
		text << "5. **Start a new branch** at the server's `" << names.mainBranch << "` and check that HEAD is that commit.\n\n"
			"   ```\n   git checkout -b " << fresh << " " << upstream << "\n   git rev-parse HEAD " << upstream << "\n   ```\n\n";
		text << "6. **Cherry-pick in groups, oldest first.**\n\n"
			"   ```\n   git -c merge.conflictStyle=diff3 cherry-pick <oldest> <next> ...\n   ```\n\n"
			"   On a conflict (judgment): read the diff (`git diff`), resolve each file (keep `" << names.mainBranch << "`'s side, yours, or both), then\n\n"
			"   ```\n   git add -- <file>\n   git -c core.editor=true cherry-pick --continue\n   ```\n\n"
			"   To give up and put everything back:\n\n"
			"   ```\n   git cherry-pick --abort\n   git checkout " << branch << "\n   git branch -D " << fresh << "\n   ```\n\n"
			"   The backup `" << backup << "` stays either way.\n\n";
		text << "7. **Verify.** Clean status, and the difference to `" << names.mainBranch << "` only in your own files; then build and run the tests"
			" (and the machine test where there is one).\n\n"
			"   ```\n   git status\n   git diff " << upstream << " --stat\n";
		if (withSetup && !setup.buildCommand.empty())
		{
			ReplayCommand build;
			build.program = setup.buildCommand.front();
			build.arguments.assign(setup.buildCommand.begin() + 1, setup.buildCommand.end());
			text << "   " << build.Line() << "\n";
		}
		if (withSetup && !setup.testCommand.empty())
		{
			ReplayCommand tests;
			tests.program = setup.testCommand.front();
			tests.arguments.assign(setup.testCommand.begin() + 1, setup.testCommand.end());
			text << "   " << tests.Line() << "\n";
		}
		text << "   ```\n\n";
		text << "8. **Push only when everything passes.**\n\n   ```\n   git push -u " << names.remote << " " << fresh << "\n   ```\n\n";
		if (withSetup)
		{
			text << "## Setup\n\n";
			text << "- Main branch: `" << setup.Upstream() << "`\n";
			text << "- Backup name: `" << setup.backupPattern << "`\n";
			text << "- New branch name: `" << setup.newBranchPattern << "`\n";
			if (!setup.source.empty())
				text << "- Read from: `" << setup.source << "`\n";
			text << "\n";
			if (!setup.conflictRules.empty())
			{
				text << "### Conflict rules\n\n";
				for (const ReplayConflictRule& rule : setup.conflictRules)
					text << "- `" << rule.glob << "`: take " << (rule.take == "master" ? "`" + setup.mainBranch + "`'s side" : std::string("your side")) << "\n";
				text << "\n";
			}
			if (!setup.checklist.empty())
			{
				text << "### Before pushing\n\n";
				for (const std::string& item : setup.checklist)
					text << "- [ ] " << item << "\n";
				text << "\n";
			}
		}
		return text.str();
	}
}

#include "RedSquirrelGuideMe.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#endif

#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		constexpr std::size_t kMaxFileBytes = 256 * 1024;
		constexpr std::size_t kMaxSteps = 30;
		constexpr std::size_t kMaxText = 2000;

		std::filesystem::path ProgramFolder()
		{
#ifdef _WIN32
			wchar_t path[MAX_PATH] = {};
			const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
			return (length > 0 ? std::filesystem::path(path).parent_path() : std::filesystem::path());
#else
			std::error_code error;
			const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
			return (error ? std::filesystem::path() : self.parent_path());
#endif
		}

		std::string SystemClock()
		{
			const std::time_t now = std::time(nullptr);
			std::tm parts{};
#ifdef _WIN32
			gmtime_s(&parts, &now);
#else
			gmtime_r(&now, &parts);
#endif
			char text[32] = {};
			std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
			return text;
		}

		bool Known(const std::vector<std::string>& list, const std::string& word)
		{
			return std::find(list.begin(), list.end(), word) != list.end();
		}

		std::string Joined(const std::vector<std::string>& list)
		{
			std::string text;
			for (const std::string& word : list)
				text += (text.empty() ? "" : ", ") + word;
			return text;
		}

		bool GoodId(const std::string& id)
		{
			if (id.empty() || id.size() > 64)
				return false;
			return std::all_of(id.begin(), id.end(), [](unsigned char letter) { return std::islower(letter) || std::isdigit(letter) || letter == '-' || letter == '_'; });
		}

		// A string member. False with a reason when it is the wrong kind or too long (or missing, when required).
		bool TextMember(const Json& object, const char* name, bool required, std::string& out, std::string& reason)
		{
			out.clear();
			if (!object.contains(name))
			{
				if (required)
					reason = std::string("missing '") + name + "'";
				return !required;
			}
			const Json& value = object.at(name);
			if (!value.is_string() || (required && value.get<std::string>().empty()))
			{
				reason = std::string("'") + name + "' must be " + (required ? "a non-empty text" : "a text");
				return false;
			}
			out = value.get<std::string>();
			if (out.size() > kMaxText)
			{
				reason = std::string("'") + name + "' is longer than " + std::to_string(kMaxText) + " characters";
				return false;
			}
			return true;
		}

		// The first {name} of a note that no event brings; empty when all are known. unclosed: a { without a }.
		std::string UnknownNoteField(const std::string& note, bool& unclosed)
		{
			unclosed = false;
			for (std::size_t at = 0; at < note.size(); ++at)
			{
				if (note[at] != '{')
					continue;
				const std::size_t close = note.find('}', at);
				if (close == std::string::npos)
				{
					unclosed = true;
					return {};
				}
				const std::string name = note.substr(at + 1, close - at - 1);
				if (!Known(GuideNoteFields(), name))
					return name;
				at = close;
			}
			return {};
		}

		std::string StepLabel(std::size_t index, const Json& step)
		{
			std::string label = "step " + std::to_string(index + 1);
			if (step.is_object() && step.contains("id") && step.at("id").is_string() && !step.at("id").get<std::string>().empty())
				label += " '" + step.at("id").get<std::string>() + "'";
			return label;
		}

		std::string ReadText(const std::filesystem::path& file, bool& tooBig)
		{
			tooBig = false;
			std::error_code error;
			if (std::filesystem::file_size(file, error) > kMaxFileBytes)
			{
				tooBig = true;
				return {};
			}
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}
	}

	const std::vector<std::string>& GuideEvents()
	{
		static const std::vector<std::string> events = { "branch.focused", "git.page.opened", "pr.checks.ran", "tests.static.ran", "review.done" };
		return events;
	}

	const std::vector<std::string>& GuidePlaces()
	{
		static const std::vector<std::string> places = { "home", "ask", "code", "git", "pr", "tests", "flows", "memory", "settings" };
		return places;
	}

	const std::vector<std::string>& GuideNoteFields()
	{
		static const std::vector<std::string> fields = { "branch", "page", "findings" };
		return fields;
	}

	std::string GuideProblem::Text() const
	{
		return file + ": " + (step.empty() ? std::string() : step + ": ") + reason;
	}

	const char* GuideStepStateName(GuideStepState state)
	{
		return (state == GuideStepState::Done ? "done" : state == GuideStepState::Skipped ? "skipped" : "open");
	}

	std::optional<GuideRoute> ParseGuideRoute(const std::string& text, const std::string& fileName, std::vector<GuideProblem>& problems)
	{
		const std::size_t before = problems.size();
		const auto problem = [&](const std::string& step, const std::string& reason) { problems.push_back({ fileName, step, reason }); };

		Json document;
		try
		{
			document = Json::parse(text);
		}
		catch (const Json::parse_error& broken)
		{
			problem({}, "not valid JSON (near byte " + std::to_string(broken.byte) + ")");
			return std::nullopt;
		}
		if (!document.is_object())
		{
			problem({}, "a route is one JSON object");
			return std::nullopt;
		}

		GuideRoute route;
		route.file = fileName;
		std::string reason;
		static const std::set<std::string> routeKeys = { "$schema", "id", "version", "title", "goal", "steps" };
		for (const auto& item : document.items())
			if (routeKeys.count(item.key()) == 0)
				problem({}, "unknown field '" + item.key() + "'");
		if (!TextMember(document, "id", true, route.id, reason))
			problem({}, reason);
		else if (!GoodId(route.id))
			problem({}, "id '" + route.id + "' may hold lower case letters, digits, - and _ only (64 at most)");
		if (document.contains("version") && document.at("version").is_number_integer() && document.at("version").get<long long>() >= 1
			&& document.at("version").get<long long>() < 100000)
			route.version = document.at("version").get<int>();
		else
			problem({}, "'version' must be a whole number from 1");
		if (!TextMember(document, "title", true, route.title, reason))
			problem({}, reason);
		if (!TextMember(document, "goal", false, route.goal, reason))
			problem({}, reason);
		if (!document.contains("steps") || !document.at("steps").is_array() || document.at("steps").empty())
		{
			problem({}, "'steps' must be a list with at least one step");
			return std::nullopt;
		}
		const Json& steps = document.at("steps");
		if (steps.size() > kMaxSteps)
			problem({}, "more than " + std::to_string(kMaxSteps) + " steps");

		std::map<std::string, std::size_t> firstAt;
		static const std::set<std::string> stepKeys = { "id", "place", "page", "highlight", "title", "why", "done_on", "note", "required" };
		for (std::size_t index = 0; index < steps.size() && index < kMaxSteps; ++index)
		{
			const Json& item = steps[index];
			const std::string label = StepLabel(index, item);
			if (!item.is_object())
			{
				problem(label, "a step is a JSON object");
				continue;
			}
			GuideStep step;
			for (const auto& member : item.items())
				if (stepKeys.count(member.key()) == 0)
					problem(label, "unknown field '" + member.key() + "'");
			if (!TextMember(item, "id", true, step.id, reason))
				problem(label, reason);
			else if (!GoodId(step.id))
				problem(label, "id '" + step.id + "' may hold lower case letters, digits, - and _ only (64 at most)");
			else if (const auto seen = firstAt.find(step.id); seen != firstAt.end())
				problem(label, "step id '" + step.id + "' is used twice (steps " + std::to_string(seen->second + 1) + " and " + std::to_string(index + 1) + ")");
			else
				firstAt[step.id] = index;
			if (!TextMember(item, "place", true, step.place, reason))
				problem(label, reason);
			else if (!Known(GuidePlaces(), step.place))
				problem(label, "unknown place '" + step.place + "' (known: " + Joined(GuidePlaces()) + ")");
			if (!TextMember(item, "page", false, step.page, reason))
				problem(label, reason);
			if (!TextMember(item, "highlight", false, step.highlight, reason))
				problem(label, reason);
			if (!TextMember(item, "title", true, step.title, reason))
				problem(label, reason);
			if (!TextMember(item, "why", true, step.why, reason))
				problem(label, reason);
			if (!TextMember(item, "done_on", true, step.doneOn, reason))
				problem(label, reason);
			else if (!Known(GuideEvents(), step.doneOn))
				problem(label, "unknown event '" + step.doneOn + "' (known: " + Joined(GuideEvents()) + ")");
			if (!TextMember(item, "note", false, step.note, reason))
				problem(label, reason);
			else
			{
				bool unclosed = false;
				const std::string field = UnknownNoteField(step.note, unclosed);
				if (unclosed)
					problem(label, "'note' has a { without a }");
				else if (!field.empty())
					problem(label, "'note' uses {" + field + "}, which no event brings (known: " + Joined(GuideNoteFields()) + ")");
			}
			if (item.contains("required"))
			{
				if (item.at("required").is_boolean())
					step.required = item.at("required").get<bool>();
				else
					problem(label, "'required' must be true or false");
			}
			route.steps.push_back(std::move(step));
		}
		if (problems.size() != before)
			return std::nullopt;
		return route;
	}

	GuideLoad LoadGuideRoutes(const std::filesystem::path& folder)
	{
		GuideLoad result;
		result.folder = folder;
		std::error_code error;
		if (folder.empty() || !std::filesystem::is_directory(folder, error))
		{
			result.problems.push_back({ folder.empty() ? std::string("routes") : ToUtf8(folder), {}, "the routes folder is not there" });
			result.badFiles = 1;
			return result;
		}
		std::vector<std::filesystem::path> files;
		for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
			if (entry->is_regular_file(error) && entry->path().extension() == ".json")
				files.push_back(entry->path());
		std::sort(files.begin(), files.end());
		std::map<std::string, std::string> idOwner;
		for (const std::filesystem::path& file : files)
		{
			const std::string name = ToUtf8(file.filename());
			const std::size_t before = result.problems.size();
			bool tooBig = false;
			const std::string text = ReadText(file, tooBig);
			if (tooBig)
				result.problems.push_back({ name, {}, "the file is larger than " + std::to_string(kMaxFileBytes / 1024) + " KB" });
			else if (std::optional<GuideRoute> route = ParseGuideRoute(text, name, result.problems))
			{
				if (const auto owner = idOwner.find(route->id); owner != idOwner.end())
					result.problems.push_back({ name, {}, "route id '" + route->id + "' is already used by " + owner->second });
				else
				{
					idOwner[route->id] = name;
					result.routes.push_back(std::move(*route));
				}
			}
			if (result.problems.size() != before)
				++result.badFiles;
		}
		return result;
	}

	std::filesystem::path GuideRoutesFolder()
	{
		std::vector<std::filesystem::path> candidates;
		if (const std::filesystem::path program = ProgramFolder(); !program.empty())
			candidates.push_back(program / "data" / "guideme" / "routes");
#ifdef REDSQUIRREL_SOURCE_GUIDEME
		candidates.push_back(FromUtf8(REDSQUIRREL_SOURCE_GUIDEME));
#endif
		std::error_code error;
		for (const std::filesystem::path& candidate : candidates)
			if (std::filesystem::is_directory(candidate, error))
				return candidate;
		return {};
	}

	std::filesystem::path ResolveGuideFolder(const std::string& folder)
	{
		std::string text = folder;
		std::replace(text.begin(), text.end(), '\\', '/');   // a script written for Windows runs anywhere
		const std::filesystem::path given = FromUtf8(text);
		std::error_code error;
		if (given.empty() || given.is_absolute() || std::filesystem::is_directory(given, error))
			return given;
		std::vector<std::filesystem::path> bases;
		for (std::filesystem::path at = ProgramFolder(); !at.empty(); at = at.parent_path())
		{
			bases.push_back(at);
			if (at == at.parent_path())
				break;
		}
#ifdef REDSQUIRREL_SOURCE_GUIDEME
		bases.push_back(FromUtf8(REDSQUIRREL_SOURCE_GUIDEME).parent_path().parent_path().parent_path());   // data/guideme/routes -> the source root
#endif
		for (const std::filesystem::path& base : bases)
			if (std::filesystem::is_directory(base / given, error))
				return (base / given).lexically_normal();
		return given;   // not found: the loader reports it under Problems
	}

	GuideEventBus& GuideEventBus::Instance()
	{
		static GuideEventBus bus;
		return bus;
	}

	void GuideEventBus::Emit(const std::string& name, std::map<std::string, std::string> data)
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (pending.size() >= 64)
			pending.erase(pending.begin());   // nobody is draining: keep the newest
		pending.push_back({ name, std::move(data) });
	}

	std::vector<GuideEvent> GuideEventBus::Take()
	{
		std::lock_guard<std::mutex> lock(mutex);
		std::vector<GuideEvent> taken;
		taken.swap(pending);
		return taken;
	}

	std::string FillGuideNote(const std::string& note, const std::map<std::string, std::string>& data)
	{
		std::string text;
		for (std::size_t at = 0; at < note.size(); ++at)
		{
			const std::size_t close = note[at] == '{' ? note.find('}', at) : std::string::npos;
			if (close == std::string::npos)
			{
				text += note[at];
				continue;
			}
			const auto found = data.find(note.substr(at + 1, close - at - 1));
			text += (found != data.end() && !found->second.empty() ? found->second : std::string("-"));
			at = close;
		}
		return text;
	}

	bool GuideStepMatches(const GuideStep& step, const GuideEvent& event)
	{
		if (step.doneOn != event.name)
			return false;
		if (const auto page = event.data.find("page"); page != event.data.end() && !step.page.empty())
			return (Lower(step.page) == Lower(page->second));
		return true;
	}

	GuideMe::GuideMe(UserDataStore& userData, std::string (*now)()) : store(userData), clock(now) {}

	std::string GuideMe::Now() const
	{
		return (clock != nullptr ? clock() : SystemClock());
	}

	void GuideMe::SetRoutes(GuideLoad loaded)
	{
		load = std::move(loaded);
		if (!active.empty() && FindRoute(active) == nullptr)
			active.clear();   // the route went away with the reload
	}

	const GuideRoute* GuideMe::FindRoute(const std::string& id) const
	{
		const auto found = std::find_if(load.routes.begin(), load.routes.end(), [&id](const GuideRoute& route) { return (route.id == id); });
		return (found != load.routes.end() ? &*found : nullptr);
	}

	void GuideMe::SetRepository(const std::string& repoId)
	{
		if (repoId == repository)
			return;
		repository = repoId;
		active.clear();   // the route in front belongs to the repository it was started in
		restartNote.clear();
	}

	GuideMe::Saved GuideMe::Read(const std::string& routeId) const
	{
		Saved saved;
		if (repository.empty() || routeId.empty())
			return saved;
		const Json found = store.At("guideme", { "repositories", repository, "routes", routeId });
		if (!found.is_object())
			return saved;
		saved.version = found.value("version", 0);
		saved.started = found.value("started", std::string());
		saved.lastUsed = found.value("lastUsed", std::string());
		saved.finished = found.value("finished", std::string());
		if (found.contains("steps") && found.at("steps").is_object())
			for (const auto& member : found.at("steps").items())
			{
				if (!member.value().is_object())
					continue;
				const std::string state = member.value().value("state", std::string("open"));
				saved.steps[member.key()] = { state == "done" ? GuideStepState::Done : state == "skipped" ? GuideStepState::Skipped : GuideStepState::Open,
					member.value().value("note", std::string()) };
			}
		return saved;
	}

	void GuideMe::Write(const std::string& routeId, const Saved& saved)
	{
		if (repository.empty())
			return;
		Json steps = Json::object();
		for (const auto& [id, state] : saved.steps)
			steps[id] = { { "state", GuideStepStateName(state.first) }, { "note", state.second } };
		store.SetAt("guideme", { "repositories", repository, "routes", routeId },
			Json{ { "version", saved.version }, { "started", saved.started }, { "lastUsed", saved.lastUsed }, { "finished", saved.finished }, { "steps", steps } });
	}

	bool GuideMe::Start(const std::string& routeId)
	{
		const GuideRoute* route = FindRoute(routeId);
		if (route == nullptr || repository.empty())
			return false;
		Saved saved = Read(routeId);
		restartNote.clear();
		if (saved.version != 0 && saved.version != route->version)
		{
			restartNote = "This route changed (version " + std::to_string(saved.version) + " to " + std::to_string(route->version)
				+ "), so it starts again for this repository.";
			saved = Saved();
		}
		if (saved.version == 0)
		{
			saved.version = route->version;
			saved.started = Now();
		}
		saved.lastUsed = Now();
		Write(routeId, saved);
		active = routeId;
		return true;
	}

	void GuideMe::Leave()
	{
		active.clear();
	}

	void GuideMe::Close()
	{
		active.clear();
	}

	void GuideMe::Restart(const std::string& routeId)
	{
		if (repository.empty())
			return;
		store.SetAt("guideme", { "repositories", repository, "routes", routeId }, Json::object());
		Start(routeId);
	}

	void GuideMe::ResetRepository()
	{
		active.clear();
		restartNote.clear();
		if (repository.empty())
			return;
		store.SetAt("guideme", { "repositories", repository }, Json::object());
	}

	std::string GuideMe::CurrentStepId() const
	{
		const GuideRoute* route = ActiveRoute();
		if (route == nullptr)
			return {};
		const Saved saved = Read(route->id);
		for (const GuideStep& step : route->steps)
			if (const auto found = saved.steps.find(step.id); found == saved.steps.end() || found->second.first == GuideStepState::Open)
				return step.id;
		return {};
	}

	bool GuideMe::Finished() const
	{
		return (ActiveRoute() != nullptr && CurrentStepId().empty());
	}

	GuideStepState GuideMe::StateOf(const std::string& stepId) const
	{
		const Saved saved = Read(active);
		const auto found = saved.steps.find(stepId);
		return (found != saved.steps.end() ? found->second.first : GuideStepState::Open);
	}

	std::string GuideMe::NoteOf(const std::string& stepId) const
	{
		const Saved saved = Read(active);
		const auto found = saved.steps.find(stepId);
		return (found != saved.steps.end() ? found->second.second : std::string());
	}

	GuideRouteProgress GuideMe::ProgressOf(const std::string& routeId) const
	{
		GuideRouteProgress progress;
		const GuideRoute* route = FindRoute(routeId);
		if (route == nullptr)
			return progress;
		progress.total = static_cast<int>(route->steps.size());
		const Saved saved = Read(routeId);
		if (saved.version != route->version)
			return progress;   // never started here, or the route changed since: it begins again when picked
		progress.started = true;
		for (const GuideStep& step : route->steps)
			if (const auto found = saved.steps.find(step.id); found != saved.steps.end() && found->second.first != GuideStepState::Open)
				++progress.passed;
		progress.finished = (progress.passed >= progress.total);
		return progress;
	}

	std::string GuideMe::ProgressText(const std::string& routeId) const
	{
		const GuideRouteProgress progress = ProgressOf(routeId);
		return std::to_string(progress.passed) + " of " + std::to_string(progress.total);
	}

	bool GuideMe::Skip(std::string* why)
	{
		const GuideRoute* route = ActiveRoute();
		const std::string current = CurrentStepId();
		if (route == nullptr || current.empty())
		{
			if (why != nullptr)
				*why = "There is no open step to skip.";
			return false;
		}
		const auto step = std::find_if(route->steps.begin(), route->steps.end(), [&current](const GuideStep& item) { return (item.id == current); });
		if (step->required)
		{
			if (why != nullptr)
				*why = "This step is required: do it to go on.";
			return false;
		}
		Saved saved = Read(route->id);
		saved.steps[current] = { GuideStepState::Skipped, std::string() };
		saved.lastUsed = Now();
		bool anyOpen = false;
		for (const GuideStep& other : route->steps)
			if (const auto found = saved.steps.find(other.id); found == saved.steps.end() || found->second.first == GuideStepState::Open)
				anyOpen = true;
		if (!anyOpen)
			saved.finished = Now();
		Write(route->id, saved);
		return true;
	}

	int GuideMe::Emit(const GuideEvent& event)
	{
		const GuideRoute* route = ActiveRoute();
		if (route == nullptr)
			return 0;
		Saved saved = Read(route->id);
		int ticked = 0;
		bool anyOpen = false;
		for (const GuideStep& step : route->steps)
		{
			const auto found = saved.steps.find(step.id);
			const bool open = (found == saved.steps.end() || found->second.first == GuideStepState::Open);
			if (open && GuideStepMatches(step, event))
			{
				saved.steps[step.id] = { GuideStepState::Done, FillGuideNote(step.note, event.data) };
				++ticked;
			}
			else if (open)
				anyOpen = true;
		}
		if (ticked == 0)
			return 0;
		saved.lastUsed = Now();
		if (!anyOpen)
			saved.finished = Now();
		Write(route->id, saved);
		return ticked;
	}
}

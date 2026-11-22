#include "RedSquirrelActionLog.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <mutex>
#include <regex>
#include <system_error>

#include "RedSquirrelPaths.h"
#include "RedSquirrelThreads.h"
#include "RedSquirrelBranchReplay.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t MaxQueuedEntries = 8192;   // a flood drops the oldest entries, never blocks a caller
		constexpr std::int64_t MillisPerDay = 86400000;

		thread_local int sourceOverride = -1;   // -1 = none, else an ActionSource
		thread_local int quietDepth = 0;
		thread_local int suppressDepth = 0;

		struct ActionState
		{
			std::mutex mutex;   // short: the queue, the memory ring and the settings
			std::condition_variable entryQueued;
			std::condition_variable entryWritten;
			std::deque<ActionEntry> queue;
			std::deque<ActionEntry> memory;
			unsigned long long queued = 0;
			unsigned long long written = 0;
			std::uint64_t revision = 0;
			ActionLogSettings settings;
			bool configured = false;
			bool writerRunning = false;
			bool writerStopping = false;
			bool writerReady = false;   // the writer pruned old files and read the newest entries back
			std::thread writer;
			std::thread::id writerId;
			std::mutex lifecycle;   // Configure and Shutdown one at a time
		};

		void StopWriterAtExit();

		ActionState& State()
		{
			static ActionState* const state = []
			{
				ActionState* created = new ActionState();
				std::atexit(StopWriterAtExit);
				return created;
			}();
			return *state;
		}

		std::int64_t NowMillis(const ActionLogSettings& settings)
		{
			if (settings.clockMillis)
				return settings.clockMillis();
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
		}

		// Days since 1970-01-01 of a civil date (proleptic Gregorian) and back.
		std::int64_t DaysFromCivil(std::int64_t year, unsigned month, unsigned day)
		{
			year -= (month <= 2) ? 1 : 0;
			const std::int64_t era = ((year >= 0) ? year : (year - 399)) / 400;
			const unsigned yearOfEra = static_cast<unsigned>(year - era * 400);
			const unsigned dayOfYear = (153 * ((month > 2) ? (month - 3) : (month + 9)) + 2) / 5 + day - 1;
			const unsigned dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
			return (era * 146097 + static_cast<std::int64_t>(dayOfEra) - 719468);
		}

		void CivilFromDays(std::int64_t days, std::int64_t& year, unsigned& month, unsigned& day)
		{
			days += 719468;
			const std::int64_t era = ((days >= 0) ? days : (days - 146096)) / 146097;
			const unsigned dayOfEra = static_cast<unsigned>(days - era * 146097);
			const unsigned yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
			year = static_cast<std::int64_t>(yearOfEra) + era * 400;
			const unsigned dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
			const unsigned monthPart = (5 * dayOfYear + 2) / 153;
			day = dayOfYear - (153 * monthPart + 2) / 5 + 1;
			month = (monthPart < 10) ? (monthPart + 3) : (monthPart - 9);
			year += (month <= 2) ? 1 : 0;
		}

		std::int64_t FloorDiv(std::int64_t value, std::int64_t divisor)
		{
			std::int64_t quotient = value / divisor;
			if ((value % divisor) != 0 && ((value < 0) != (divisor < 0)))
				--quotient;
			return quotient;
		}

		// "2026-11-18T17:59:20.801" for a moment shifted by offsetMinutes (0 = UTC), without a zone suffix.
		std::string Stamp(std::int64_t utcMillis, int offsetMinutes)
		{
			const std::int64_t shifted = utcMillis + static_cast<std::int64_t>(offsetMinutes) * 60000;
			const std::int64_t days = FloorDiv(shifted, MillisPerDay);
			const std::int64_t inDay = shifted - days * MillisPerDay;
			std::int64_t year = 0;
			unsigned month = 0, day = 0;
			CivilFromDays(days, year, month, day);
			char text[48];
			std::snprintf(text, sizeof(text), "%04lld-%02u-%02uT%02lld:%02lld:%02lld.%03lld", static_cast<long long>(year), month, day,
				static_cast<long long>(inDay / 3600000), static_cast<long long>((inDay / 60000) % 60), static_cast<long long>((inDay / 1000) % 60),
				static_cast<long long>(inDay % 1000));
			return text;
		}

		std::string OffsetText(int offsetMinutes)
		{
			char text[16];
			const int magnitude = (offsetMinutes < 0) ? -offsetMinutes : offsetMinutes;
			std::snprintf(text, sizeof(text), "%c%02d:%02d", (offsetMinutes < 0) ? '-' : '+', magnitude / 60, magnitude % 60);
			return text;
		}

		// Reads count digits at text[position] into value and moves on; false when something else stands there.
		bool ReadDigits(const std::string& text, std::size_t& position, std::size_t count, int& value)
		{
			if (position + count > text.size())
				return false;
			int parsed = 0;
			for (std::size_t index = 0; index < count; ++index)
			{
				const char digit = text[position + index];
				if (digit < '0' || digit > '9')
					return false;
				parsed = parsed * 10 + (digit - '0');
			}
			value = parsed;
			position += count;
			return true;
		}

		bool ReadSeparator(const std::string& text, std::size_t& position, char separator)
		{
			if (position >= text.size() || text[position] != separator)
				return false;
			++position;
			return true;
		}

		// "2026-11-18" at the start of text (position moves behind it).
		bool ReadDate(const std::string& text, std::size_t& position, std::int64_t& dayNumber)
		{
			int year = 0, month = 0, day = 0;
			if (!ReadDigits(text, position, 4, year) || !ReadSeparator(text, position, '-') || !ReadDigits(text, position, 2, month)
				|| !ReadSeparator(text, position, '-') || !ReadDigits(text, position, 2, day))
				return false;
			dayNumber = DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
			return true;
		}

		bool ParseStamp(const std::string& text, std::int64_t& utcMillis)
		{
			std::size_t position = 0;
			std::int64_t dayNumber = 0;
			int hour = 0, minute = 0, second = 0, millis = 0;
			if (!ReadDate(text, position, dayNumber) || !ReadSeparator(text, position, 'T') || !ReadDigits(text, position, 2, hour)
				|| !ReadSeparator(text, position, ':') || !ReadDigits(text, position, 2, minute) || !ReadSeparator(text, position, ':')
				|| !ReadDigits(text, position, 2, second) || !ReadSeparator(text, position, '.') || !ReadDigits(text, position, 3, millis)
				|| !ReadSeparator(text, position, 'Z'))
				return false;
			utcMillis = dayNumber * MillisPerDay + hour * 3600000LL + minute * 60000LL + second * 1000LL + millis;
			return true;
		}

		int LocalOffsetMinutes(std::int64_t utcMillis)
		{
			const std::time_t seconds = static_cast<std::time_t>(FloorDiv(utcMillis, 1000));
			std::tm local{};
#ifdef _WIN32
			if (localtime_s(&local, &seconds) != 0)
				return 0;
#else
			if (localtime_r(&seconds, &local) == nullptr)
				return 0;
#endif
			const std::int64_t localSeconds = DaysFromCivil(local.tm_year + 1900, static_cast<unsigned>(local.tm_mon + 1), static_cast<unsigned>(local.tm_mday)) * 86400
				+ local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
			return static_cast<int>((localSeconds - static_cast<std::int64_t>(seconds)) / 60);
		}

		std::string DayName(std::int64_t utcMillis)
		{
			return Stamp(utcMillis, 0).substr(0, 10);
		}

		// "actions-2026-11-18.jsonl" or "actions-2026-11-18.2.jsonl": the day number of the file, or false for a foreign name.
		bool DayOfFileName(const std::string& name, std::int64_t& dayNumber)
		{
			if (name.rfind("actions-", 0) != 0 || name.size() < 24 || name.substr(name.size() - 6) != ".jsonl")
				return false;
			std::size_t position = 8;
			return ReadDate(name, position, dayNumber);
		}

		std::filesystem::path FolderOf(const ActionLogSettings& settings)
		{
			return (settings.folder.empty() ? (DefaultDataFolder() / "actions") : settings.folder);
		}

		void Prune(const std::filesystem::path& folder, std::int64_t nowMillis, int maxAgeDays)
		{
			std::error_code problem;
			const std::int64_t today = FloorDiv(nowMillis, MillisPerDay);
			std::vector<std::filesystem::path> doomed;
			for (const std::filesystem::directory_entry& item : std::filesystem::directory_iterator(folder, problem))
			{
				std::int64_t dayNumber = 0;
				if (item.is_regular_file(problem) && DayOfFileName(item.path().filename().string(), dayNumber) && (today - dayNumber) > maxAgeDays)
					doomed.push_back(item.path());
			}
			for (const std::filesystem::path& file : doomed)
				std::filesystem::remove(file, problem);
		}

		// The newest entries on the disk, oldest first, at most maxCount.
		std::vector<ActionEntry> ReadBack(const std::filesystem::path& folder, std::size_t maxCount)
		{
			std::error_code problem;
			std::vector<std::filesystem::path> files;
			for (const std::filesystem::directory_entry& item : std::filesystem::directory_iterator(folder, problem))
			{
				std::int64_t dayNumber = 0;
				if (item.is_regular_file(problem) && DayOfFileName(item.path().filename().string(), dayNumber))
					files.push_back(item.path());
			}
			std::sort(files.begin(), files.end(), [](const std::filesystem::path& left, const std::filesystem::path& right) { return (left.filename().string() > right.filename().string()); });
			std::vector<ActionEntry> collected;   // newest file first, but each file in time order
			for (const std::filesystem::path& file : files)
			{
				std::vector<ActionEntry> fromFile;
				std::ifstream stream(file, std::ios::binary);
				std::string line;
				while (std::getline(stream, line))
				{
					const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
					ActionEntry entry;
					if (!parsed.is_discarded() && ActionEntryFromJson(parsed, entry))
						fromFile.push_back(entry);
				}
				collected.insert(collected.begin(), fromFile.begin(), fromFile.end());
				if (collected.size() >= maxCount)
					break;
			}
			std::stable_sort(collected.begin(), collected.end(), [](const ActionEntry& left, const ActionEntry& right) { return (left.utcMillis < right.utcMillis); });
			if (collected.size() > maxCount)
				collected.erase(collected.begin(), collected.begin() + static_cast<std::ptrdiff_t>(collected.size() - maxCount));
			return collected;
		}

		struct DayFile
		{
			std::string day;
			std::filesystem::path path;
			std::uintmax_t bytes = 0;
			bool open = false;
		};

		void AppendLine(const ActionLogSettings& settings, const std::filesystem::path& folder, DayFile& current, const ActionEntry& entry, std::int64_t& lastPruneDay)
		{
			const std::string day = DayName(entry.utcMillis);
			std::error_code problem;
			if (!current.open || current.day != day)
			{
				current.day = day;
				current.path = folder / ("actions-" + day + ".jsonl");
				current.bytes = std::filesystem::exists(current.path, problem) ? std::filesystem::file_size(current.path, problem) : 0;
				current.open = true;
				const std::int64_t today = FloorDiv(NowMillis(settings), MillisPerDay);
				if (today != lastPruneDay)
				{
					lastPruneDay = today;
					Prune(folder, NowMillis(settings), settings.maxAgeDays);
				}
			}
			const std::string line = ActionEntryToJson(entry).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
			if (current.bytes > 0 && current.bytes + line.size() > settings.maxFileBytes)
			{
				for (int number = 1; number < 100000; ++number)
				{
					const std::filesystem::path moved = folder / ("actions-" + day + "." + std::to_string(number) + ".jsonl");
					if (!std::filesystem::exists(moved, problem))
					{
						std::filesystem::rename(current.path, moved, problem);
						break;
					}
				}
				current.bytes = 0;
			}
			std::ofstream stream(current.path, std::ios::binary | std::ios::app);
			if (!stream)
				return;   // an unwritable folder never stops the program: the entry stays in memory
			stream.write(line.data(), static_cast<std::streamsize>(line.size()));
			stream.flush();
			current.bytes += line.size();
		}

		void RunWriter(ActionState* state, ActionLogSettings settings)
		{
			SetThreadRoleName("action log");
			const std::filesystem::path folder = FolderOf(settings);
			std::error_code problem;
			std::filesystem::create_directories(folder, problem);
			std::int64_t lastPruneDay = FloorDiv(NowMillis(settings), MillisPerDay);
			Prune(folder, NowMillis(settings), settings.maxAgeDays);
			{
				const std::vector<ActionEntry> older = ReadBack(folder, settings.memoryEntries);
				std::scoped_lock lock(state->mutex);
				const std::int64_t boundary = state->memory.empty() ? INT64_MAX : state->memory.front().utcMillis;
				std::vector<ActionEntry> fresh;
				for (const ActionEntry& entry : older)
					if (entry.utcMillis < boundary)
						fresh.push_back(entry);
				state->memory.insert(state->memory.begin(), fresh.begin(), fresh.end());
				while (state->memory.size() > settings.memoryEntries)
					state->memory.pop_front();
				++state->revision;
				state->writerReady = true;
				state->entryWritten.notify_all();
			}
			DayFile current;
			std::unique_lock<std::mutex> lock(state->mutex);
			while (true)
			{
				state->entryQueued.wait(lock, [state] { return (!state->queue.empty() || state->writerStopping); });
				if (state->queue.empty())
					return;   // stopping and everything is written
				ActionEntry entry = std::move(state->queue.front());
				state->queue.pop_front();
				lock.unlock();
				try
				{
					AppendLine(settings, folder, current, entry, lastPruneDay);
				}
				catch (...)
				{
					// the entry stays in memory; an escape would end the process and leave Flush waiting
				}
				lock.lock();
				++state->written;
				state->entryWritten.notify_all();
			}
		}

		void StopWriter(ActionState& state)
		{
			std::scoped_lock lifecycle(state.lifecycle);
			std::thread writer;
			{
				std::scoped_lock lock(state.mutex);
				if (!state.writerRunning)
					return;
				state.writerStopping = true;
				state.entryQueued.notify_all();
				writer = std::move(state.writer);
			}
			if (writer.joinable() && writer.get_id() != std::this_thread::get_id())
				writer.join();
			std::scoped_lock lock(state.mutex);
			state.writerRunning = false;
			state.writerStopping = false;
			state.writerId = std::thread::id();
			state.configured = false;
		}

		void StopWriterAtExit()
		{
			StopWriter(State());
		}

		std::string Lowered(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return text;
		}
	}

	const char* ActionSourceName(ActionSource source)
	{
		switch (source)
		{
		case ActionSource::Person: return "person";
		case ActionSource::Chain: return "chain";
		case ActionSource::Background: return "background";
		}
		return "background";
	}

	const char* ActionKindName(ActionKind kind)
	{
		switch (kind)
		{
		case ActionKind::Outbound: return "outbound";
		case ActionKind::Process: return "process";
		case ActionKind::File: return "file";
		case ActionKind::Clipboard: return "clipboard";
		case ActionKind::Job: return "job";
		case ActionKind::Ado: return "ado";
		case ActionKind::Git: return "git";
		case ActionKind::Apace: return "apace";
		}
		return "process";
	}

	const char* ActionLevelName(ActionLevel level)
	{
		return ((level == ActionLevel::Detail) ? "detail" : "normal");
	}

	bool ActionSourceFromName(const std::string& name, ActionSource& source)
	{
		for (const ActionSource candidate : { ActionSource::Person, ActionSource::Chain, ActionSource::Background })
			if (name == ActionSourceName(candidate))
			{
				source = candidate;
				return true;
			}
		return false;
	}

	bool ActionKindFromName(const std::string& name, ActionKind& kind)
	{
		for (const ActionKind candidate : { ActionKind::Outbound, ActionKind::Process, ActionKind::File, ActionKind::Clipboard, ActionKind::Job, ActionKind::Ado, ActionKind::Git, ActionKind::Apace })
			if (name == ActionKindName(candidate))
			{
				kind = candidate;
				return true;
			}
		return false;
	}

	std::string HideActionSecrets(const std::string& text)
	{
		static const std::regex assignment(R"(\b(authorization|token|password|passwd|secret|api[-_]?key|access[-_]?token)\b(\s*[:=]\s*)(bearer\s+|basic\s+)?[^\s&"']+)", std::regex::icase);
		static const std::regex bearer(R"(\b(bearer)\s+[A-Za-z0-9._~+/=\-]{8,})", std::regex::icase);
		std::string hidden = HideCredentials(text);
		hidden = std::regex_replace(hidden, assignment, "$1$2***");
		hidden = std::regex_replace(hidden, bearer, "$1 ***");
		return hidden;
	}

	nlohmann::json ActionEntryToJson(const ActionEntry& entry)
	{
		nlohmann::json line;
		line["t"] = Stamp(entry.utcMillis, 0) + "Z";
		line["local"] = Stamp(entry.utcMillis, entry.localOffsetMinutes) + OffsetText(entry.localOffsetMinutes);
		line["source"] = ActionSourceName(entry.source);
		line["kind"] = ActionKindName(entry.kind);
		line["level"] = ActionLevelName(entry.level);
		line["target"] = HideActionSecrets(entry.target);
		line["result"] = HideActionSecrets(entry.result);
		line["ms"] = entry.durationMillis;
		line["note"] = HideActionSecrets(entry.note);
		return line;
	}

	bool ActionEntryFromJson(const nlohmann::json& line, ActionEntry& entry)
	{
		if (!line.is_object() || !line.contains("t") || !line["t"].is_string())
			return false;
		ActionEntry parsed;
		if (!ParseStamp(line["t"].get<std::string>(), parsed.utcMillis))
			return false;
		if (!ActionSourceFromName(line.value("source", std::string()), parsed.source) || !ActionKindFromName(line.value("kind", std::string()), parsed.kind))
			return false;
		parsed.level = (line.value("level", std::string("normal")) == "detail") ? ActionLevel::Detail : ActionLevel::Normal;
		parsed.localOffsetMinutes = LocalOffsetMinutes(parsed.utcMillis);
		const std::string local = line.value("local", std::string());
		if (local.size() >= 6 && (local[local.size() - 6] == '+' || local[local.size() - 6] == '-'))
		{
			std::size_t position = local.size() - 5;
			int offsetHours = 0, offsetMinutes = 0;
			if (ReadDigits(local, position, 2, offsetHours) && ReadSeparator(local, position, ':') && ReadDigits(local, position, 2, offsetMinutes))
				parsed.localOffsetMinutes = (((local[local.size() - 6] == '-') ? -1 : 1) * (offsetHours * 60 + offsetMinutes));
		}
		parsed.target = line.value("target", std::string());
		parsed.result = line.value("result", std::string());
		parsed.durationMillis = line.value("ms", static_cast<std::int64_t>(0));
		parsed.note = line.value("note", std::string());
		entry = parsed;
		return true;
	}

	ActionSourceScope::ActionSourceScope(ActionSource source) : previous(sourceOverride)
	{
		sourceOverride = static_cast<int>(source);
	}

	ActionSourceScope::~ActionSourceScope()
	{
		sourceOverride = previous;
	}

	ActionSource CurrentActionSource()
	{
		if (sourceOverride >= 0)
			return static_cast<ActionSource>(sourceOverride);
		return (IsUiThread() ? ActionSource::Person : ActionSource::Background);
	}

	ActionQuietScope::ActionQuietScope() { ++quietDepth; }
	ActionQuietScope::~ActionQuietScope() { --quietDepth; }
	ActionSuppressScope::ActionSuppressScope() { ++suppressDepth; }
	ActionSuppressScope::~ActionSuppressScope() { --suppressDepth; }

	void ActionLogConfigure(const ActionLogSettings& settings)
	{
		ActionState& state = State();
		StopWriter(state);
		std::scoped_lock lifecycle(state.lifecycle);
		std::scoped_lock lock(state.mutex);
		state.settings = settings;
		if (state.settings.memoryEntries == 0)
			state.settings.memoryEntries = 1;
		state.configured = true;
		state.writerRunning = true;
		state.writerStopping = false;
		state.writerReady = false;
		state.writer = std::thread(RunWriter, &state, state.settings);
		state.writerId = state.writer.get_id();
	}

	void ActionLogShutdown()
	{
		StopWriter(State());
	}

	void ActionLogFlush()
	{
		ActionState& state = State();
		std::unique_lock<std::mutex> lock(state.mutex);
		if (!state.writerRunning)
			return;
		const unsigned long long target = state.queued;
		state.entryWritten.wait_for(lock, std::chrono::seconds(10), [&state, target] { return ((state.writerReady && state.written >= target) || !state.writerRunning); });
	}

	void ActionRecord(ActionEntry entry)
	{
		if (suppressDepth > 0)
			return;
		ActionState& state = State();
		if (entry.source == ActionSource::Background)
			entry.source = CurrentActionSource();
		if (quietDepth > 0)
			entry.level = ActionLevel::Detail;
		std::function<std::int64_t()> clock;
		std::size_t capacity = 2000;
		{
			std::scoped_lock lock(state.mutex);
			clock = state.settings.clockMillis;
			capacity = state.settings.memoryEntries;
		}
		if (entry.utcMillis == 0)
			entry.utcMillis = clock ? clock() : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
		entry.localOffsetMinutes = LocalOffsetMinutes(entry.utcMillis);
		// Hidden here already, so not even the memory copy or a queued entry holds a secret.
		entry.target = HideActionSecrets(entry.target);
		entry.result = HideActionSecrets(entry.result);
		entry.note = HideActionSecrets(entry.note);
		std::scoped_lock lock(state.mutex);
		state.memory.push_back(entry);
		while (state.memory.size() > capacity)
			state.memory.pop_front();
		++state.revision;
		if (state.writerRunning && !state.writerStopping)
		{
			if (state.queue.size() >= MaxQueuedEntries)
			{
				state.queue.pop_front();
				++state.written;   // a dropped entry counts as done, so a flush does not wait for it
			}
			state.queue.push_back(std::move(entry));
			++state.queued;
			state.entryQueued.notify_one();
		}
	}

	void ActionRecordAt(ActionKind kind, const std::string& target, const std::string& result, std::chrono::steady_clock::time_point started, const std::string& note)
	{
		ActionEntry entry;
		entry.kind = kind;
		entry.target = target;
		entry.result = result;
		entry.note = note;
		entry.durationMillis = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
		ActionRecord(std::move(entry));
	}

	std::vector<ActionEntry> ActionLogRecent(std::size_t maxCount)
	{
		ActionState& state = State();
		std::scoped_lock lock(state.mutex);
		const std::size_t count = std::min(maxCount, state.memory.size());
		return std::vector<ActionEntry>(state.memory.end() - static_cast<std::ptrdiff_t>(count), state.memory.end());
	}

	std::uint64_t ActionLogRevision()
	{
		ActionState& state = State();
		std::scoped_lock lock(state.mutex);
		return state.revision;
	}

	std::filesystem::path ActionLogFolder()
	{
		ActionState& state = State();
		std::scoped_lock lock(state.mutex);
		return (state.configured ? FolderOf(state.settings) : std::filesystem::path());
	}

	std::thread::id ActionLogWriterThread()
	{
		ActionState& state = State();
		std::scoped_lock lock(state.mutex);
		return state.writerId;
	}

	void ActionLogClearMemory()
	{
		ActionState& state = State();
		std::scoped_lock lock(state.mutex);
		state.memory.clear();
		++state.revision;
	}

	std::string ActionHostOf(const std::string& address)
	{
		const std::string hidden = HideCredentials(address);
		const std::size_t scheme = hidden.find("://");
		if (scheme != std::string::npos)
		{
			const std::string rest = hidden.substr(scheme + 3);
			if (Lowered(hidden.substr(0, scheme)) == "file")
				return {};
			return rest;
		}
		// scp-style: [user@]host:path (not a drive letter such as C:\ or C:/)
		const std::size_t colon = hidden.find(':');
		const std::size_t at = hidden.find('@');
		if (colon != std::string::npos && colon > 1 && hidden.find('/') > colon && hidden.find('\\') > colon)
		{
			const std::size_t hostStart = (at != std::string::npos && at < colon) ? (at + 1) : 0;
			return (hidden.substr(hostStart, colon - hostStart) + "/" + hidden.substr(colon + 1));
		}
		return {};
	}
}

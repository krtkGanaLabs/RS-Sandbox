#include "RedSquirrelUserData.h"
#include "RedSquirrelActionLog.h"
#include "RedSquirrelLog.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "RedSquirrelPaths.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		std::filesystem::path WithSuffix(const std::filesystem::path& file, const char* suffix)
		{
			std::filesystem::path changed = file;
			changed += suffix;
			return changed;
		}

		std::optional<Json> ParseFile(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream)
				return std::nullopt;
			std::ostringstream text;
			text << stream.rdbuf();
			Json parsed = Json::parse(text.str(), nullptr, false);
			if (parsed.is_discarded())
				return std::nullopt;
			return parsed;
		}

		bool WriteAndFlush(const std::filesystem::path& file, const std::string& text, bool durable)
		{
#ifdef _WIN32
			FILE* handle = nullptr;
			if (_wfopen_s(&handle, file.c_str(), L"wb") != 0)
				handle = nullptr;
#else
			FILE* handle = std::fopen(file.c_str(), "wb");
#endif
			if (handle == nullptr)
				return false;
			bool written = std::fwrite(text.data(), 1, text.size(), handle) == text.size() && std::fflush(handle) == 0;
			// On the disk before the rename, so a power cut cannot leave an empty file under the real name.
			// Not for files that are rewritten after every step (agent job journals): the flush there costs about a second on a busy disk.
			if (durable)
			{
#ifdef _WIN32
				written = written && _commit(_fileno(handle)) == 0;
#else
				written = written && fsync(fileno(handle)) == 0;
#endif
			}
			return (std::fclose(handle) == 0 && written);
		}
	}

	const std::vector<UserDataArea>& UserDataAreas()
	{
		static const std::vector<UserDataArea> areas = {
			{ "settings", "settings.json", "settings", "Every app setting that is stored, never a key or token (only whether one is set)" },
			{ "sessions", "sessions.json", "sessions", "Sessions made by hand, the active session, and per repository each session's Code section and tabs" },
			{ "prompts", "prompts.json", "prompts", "The header and footer prompts of each My PRs packet playbook, and the prompts sent or copied lately" },
			{ "pr-checks", "pr-checks.json", "pr-checks", "The PR checks hidden or accepted, per branch" },
			{ "walkthrough", "walkthrough.json", "walkthrough", "The Code place's Walkthrough: the parts read and the step, per repository" },
			{ "wiki", "wiki.json", "wiki", "The Wiki page shown and the folders closed, per repository" },
			{ "test-suites", "test-suites.json", "test-suite", "Tests › Integration: the suites as edited in the editor, per repository" },
			{ "pr-checklist", "pr-checklist.json", "pr-checklist", "The review checklist per pull request: each guideline card open, ok or not ok, with a note" },
			{ "guideme", "guideme.json", "guideme", "Guide me: per repository and route, which steps are done or skipped, with a note each" },
		};
		return areas;
	}

	const UserDataArea* FindUserDataArea(const std::string& name)
	{
		const std::vector<UserDataArea>& areas = UserDataAreas();
		const auto found = std::find_if(areas.begin(), areas.end(), [&name](const UserDataArea& area) { return area.name == name; });
		return found != areas.end() ? &*found : nullptr;
	}

	Json UserDataDefaults(const std::string& area)
	{
		if (area == "settings")
			return { { "settings", Json::object() } };
		if (area == "sessions")
			return { { "manual", Json::array() }, { "active", "global" }, { "repositories", Json::object() } };
		if (area == "prompts")
			return { { "packets", Json::object() }, { "recent", Json::array() } };
		if (area == "pr-checks")
			return { { "branches", Json::object() } };
		if (area == "walkthrough" || area == "wiki" || area == "test-suites" || area == "pr-checklist" || area == "guideme")
			return { { "repositories", Json::object() } };
		return Json::object();
	}

	std::filesystem::path UserDataFolder()
	{
		return (DefaultDataFolder() / "UserData");
	}

	static bool WriteFileAtomicUnlogged(const std::filesystem::path& file, const std::string& text, std::string& error, bool keepBackup, bool durable)
	{
		AssertNotUiThread("file");
		std::error_code fileError;
		if (file.has_parent_path())
			std::filesystem::create_directories(file.parent_path(), fileError);
		const std::filesystem::path temporary = WithSuffix(file, ".tmp");
		if (!WriteAndFlush(temporary, text, durable))
		{
			error = "Cannot write " + ToUtf8(temporary) + " (is the disk full or the folder read-only?)";
			std::filesystem::remove(temporary, fileError);   // a half-written copy is not left behind
			return false;
		}
		// The copy before this one stays as .bak, but only a good one: a file cut short by a crash is not kept.
		if (keepBackup && std::filesystem::exists(file, fileError))
		{
			const bool json = file.extension() == ".json";
			if (!json || ParseFile(file))
				std::filesystem::rename(file, WithSuffix(file, ".bak"), fileError);
			if (fileError)
				fileError.clear();
		}
		std::filesystem::rename(temporary, file, fileError);
		if (fileError)
		{
			error = "Cannot replace " + ToUtf8(file) + ": " + fileError.message();
			std::error_code removeError;
			std::filesystem::remove(temporary, removeError);
			return false;
		}
		return true;
	}

	// The one entry per file written (RedSquirrelActionLog.h). The log's own folder is left out: it is written by its own thread and an
	// entry for it would make an entry for the next one. Housekeeping callers wrap the call in an ActionQuietScope (kept at detail level).
	bool WriteFileAtomic(const std::filesystem::path& file, const std::string& text, std::string& error, bool keepBackup, bool durable)
	{
		const std::chrono::steady_clock::time_point started = ActionClock();
		const bool written = WriteFileAtomicUnlogged(file, text, error, keepBackup, durable);
		const std::filesystem::path logFolder = ActionLogFolder();
		const std::filesystem::path inLog = logFolder.empty() ? std::filesystem::path() : file.lexically_relative(logFolder);
		if (!logFolder.empty() && !inLog.empty() && *inLog.begin() != "..")
			return written;
		ActionRecordAt(ActionKind::File, ToUtf8(file), written ? std::string("ok") : ("failed: " + error.substr(0, 160)), started, std::to_string(text.size()) + " bytes");
		return written;
	}

	std::optional<Json> ReadJsonWithBackup(const std::filesystem::path& file, bool* usedBackup)
	{
		AssertNotUiThread("file");
		if (usedBackup != nullptr)
			*usedBackup = false;
		if (std::optional<Json> main = ParseFile(file))
			return main;
		std::optional<Json> backup = ParseFile(WithSuffix(file, ".bak"));
		if (backup && usedBackup != nullptr)
			*usedBackup = true;
		return backup;
	}

	UserDataStore& UserDataStore::Instance()
	{
		static UserDataStore store;
		return store;
	}

	UserDataStore::~UserDataStore()
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			saverStopping = true;
		}
		saverWake.notify_all();
		if (saver.joinable())
			saver.join();
		SaveAll();
	}

	void UserDataStore::Open(const std::filesystem::path& where)
	{
		AssertNotUiThread("file");
		std::lock_guard<std::mutex> writing(writeMutex);   // always before `mutex`: a background save may be writing
		std::set<std::string> unsaved;
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (where == folder)
				return;
			unsaved = dirty;
		}
		// The files are touched with `writeMutex` only: `mutex` is taken just to read or swap the state, so a Get never waits for the disk.
		for (const std::string& area : unsaved)
			SaveArea(area);   // into the folder that is open now
		std::error_code error;
		std::filesystem::create_directories(where, error);
		std::map<std::string, Json> loadedDocuments;
		std::set<std::string> unwritten;
		std::vector<std::string> problems;
		for (const UserDataArea& area : UserDataAreas())
		{
			bool usedBackup = false;
			std::optional<Json> loaded = ReadJsonWithBackup(where / area.file, &usedBackup);
			loadedDocuments[area.name] = loaded && loaded->is_object() ? *loaded : Json::object();
			if (!std::filesystem::exists(where / area.file, error))
				unwritten.insert(area.name);   // every area has its file from the first save on, empty ones too
			else if (usedBackup || !loaded || !loaded->is_object())
			{
				// Unreadable (cut short, or not JSON): the app starts with the backup or the defaults. The next save would
				// replace the file, so it is kept beside as .bad for the person to look at.
				const std::filesystem::path broken = where / area.file;
				std::error_code copyError;
				std::filesystem::copy_file(broken, WithSuffix(broken, ".bad"), std::filesystem::copy_options::overwrite_existing, copyError);
				const std::string name = ToUtf8(broken.filename());
				problems.push_back(name + " could not be read, so " + (usedBackup ? "its backup copy" : "the defaults") + " are used. The unreadable file is kept as " + name + ".bad.");
				Log(LogLevel::Warning, problems.back());
			}
		}
		WriteSchemaFolder(where / "schema");
		std::lock_guard<std::mutex> lock(mutex);
		folder = where;
		documents = std::move(loadedDocuments);
		dirty = std::move(unwritten);
		openProblems.insert(openProblems.end(), problems.begin(), problems.end());
	}

	std::vector<std::string> UserDataStore::TakeOpenProblems()
	{
		std::lock_guard<std::mutex> lock(mutex);
		std::vector<std::string> taken;
		taken.swap(openProblems);
		return taken;
	}

	bool UserDataStore::IsOpen() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return !folder.empty();
	}

	std::filesystem::path UserDataStore::Folder() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return folder;
	}

	std::filesystem::path UserDataStore::FileOf(const std::string& area) const
	{
		const UserDataArea* found = FindUserDataArea(area);
		std::lock_guard<std::mutex> lock(mutex);
		return (found == nullptr || folder.empty() ? std::filesystem::path() : folder / found->file);
	}

	Json UserDataStore::Get(const std::string& area) const
	{
		std::lock_guard<std::mutex> lock(mutex);
		const auto found = documents.find(area);
		return (found != documents.end() ? found->second : Json::object());
	}

	Json UserDataStore::Value(const std::string& area, const std::string& key) const
	{
		const Json document = Get(area);
		return (document.contains(key) ? document.at(key) : Json());
	}

	Json UserDataStore::At(const std::string& area, const std::vector<std::string>& path) const
	{
		Json value = Get(area);
		for (const std::string& step : path)
		{
			if (!value.is_object() || !value.contains(step))
				return Json();
			Json next = std::move(value[step]);
			value = std::move(next);
		}
		return value;
	}

	void UserDataStore::SetAt(const std::string& area, const std::vector<std::string>& path, Json value)
	{
		if (path.empty())
			return;
		Update(area, [&path, &value](Json& document)
		{
			Json* at = &document;
			for (std::size_t index = 0; index + 1 < path.size(); ++index)
			{
				Json& next = (*at)[path[index]];
				if (!next.is_object())
					next = Json::object();
				at = &next;
			}
			(*at)[path.back()] = std::move(value);
		});
	}

	void UserDataStore::Put(const std::string& area, Json document)
	{
		Update(area, [&document](Json& current) { current = std::move(document); });
	}

	void UserDataStore::SetValue(const std::string& area, const std::string& key, Json value)
	{
		Update(area, [&key, &value](Json& current) { current[key] = std::move(value); });
	}

	void UserDataStore::Update(const std::string& area, const std::function<void(Json&)>& change)
	{
		if (FindUserDataArea(area) == nullptr)
			return;
		std::lock_guard<std::mutex> lock(mutex);
		Json& current = documents[area];
		if (!current.is_object())
			current = Json::object();
		Json changed = current;
		change(changed);
		if (!changed.is_object())
			changed = Json::object();
		if (changed == current)
			return;
		current = std::move(changed);
		dirty.insert(area);
	}

	void UserDataStore::SaveIfDue(std::chrono::seconds every)
	{
		const auto now = std::chrono::steady_clock::now();
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (dirty.empty() || now - lastTry < every)
				return;
			if (saveRequested)
				return;   // the last autosave has not finished
			lastTry = now;
			saveRequested = true;
			// The write (a flush to the disk, a virus scanner on Windows) must not stall a frame: the owner thread does it.
			if (!saver.joinable() && !saverStopping)
				saver = std::thread([this] { SaverLoop(); });
		}
		saverWake.notify_one();
	}

	void UserDataStore::SaverLoop()
	{
		SetThreadRoleName("user data saver");
		for (;;)
		{
			{
				std::unique_lock<std::mutex> lock(mutex);
				saverWake.wait(lock, [this] { return (saveRequested || saverStopping); });
				if (!saveRequested)
					return;   // stopping, nothing asked for
			}
			try
			{
				SaveAll();
			}
			catch (const std::exception& problem)
			{
				Log(LogLevel::Warning, std::string("The autosave stopped: ") + problem.what());   // it stays dirty and is tried again; an escape would end the process
			}
			catch (...)
			{
				Log(LogLevel::Warning, "The autosave stopped: unknown error");
			}
			std::lock_guard<std::mutex> lock(mutex);
			saveRequested = false;
		}
	}

	bool UserDataStore::SaveAll()
	{
		std::lock_guard<std::mutex> writing(writeMutex);
		std::vector<std::string> areas;
		{
			std::lock_guard<std::mutex> lock(mutex);
			areas.assign(dirty.begin(), dirty.end());
		}
		bool allWritten = true;
		for (const std::string& area : areas)
			allWritten = SaveArea(area) && allWritten;
		return allWritten;
	}

	bool UserDataStore::Save(const std::string& area)
	{
		std::lock_guard<std::mutex> writing(writeMutex);
		return SaveArea(area);
	}

	bool UserDataStore::SaveIfDirty(const std::string& area)
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (dirty.count(area) == 0)
			return true;   // nothing changed: nothing to write
		std::lock_guard<std::mutex> writing(writeMutex);
		return SaveArea(area);
	}

	// The document is copied under the lock and written without it, so setting a value never waits for the disk. A change that comes
	// while it writes keeps the area dirty for the next save.
	bool UserDataStore::SaveArea(const std::string& area)
	{
		const UserDataArea* found = FindUserDataArea(area);
		if (found == nullptr)
			return false;
		std::filesystem::path file;
		Json snapshot;
		Json written;
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (folder.empty())
				return false;
			const auto document = documents.find(area);
			snapshot = (document != documents.end() ? document->second : Json::object());
			written = WritableLocked(area, snapshot);
			file = folder / found->file;
		}
		std::string error;
		const ActionQuietScope housekeeping;   // a save of the app's own data: kept in the action log at detail level
		if (!WriteFileAtomic(file, written.dump(1, '\t', false, nlohmann::json::error_handler_t::replace), error))
			return false;
		std::lock_guard<std::mutex> lock(mutex);
		const auto document = documents.find(area);
		if (document == documents.end() ? snapshot.empty() : document->second == snapshot)
			dirty.erase(area);
		savedAt = std::chrono::steady_clock::now();
		return true;
	}

	bool UserDataStore::Dirty() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return !dirty.empty();
	}

	std::string UserDataStore::LastSaved() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (savedAt == std::chrono::steady_clock::time_point{})
			return dirty.empty() ? "nothing changed yet" : "not saved yet";
		const long long seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - savedAt).count();
		return ((dirty.empty() ? "saved " : "changes waiting · saved ") + (seconds < 60 ? std::to_string(seconds) + " s ago" : std::to_string(seconds / 60) + " min ago"));
	}

	void UserDataStore::GuardSecret(const std::string& secret)
	{
		// Very short values would cut ordinary words; a key or token is never that short.
		if (secret.size() < 6)
			return;
		std::lock_guard<std::mutex> lock(mutex);
		if (std::find(secrets.begin(), secrets.end(), secret) == secrets.end())
			secrets.push_back(secret);
	}

	Json UserDataStore::ForWriting(const std::string& area, Json document) const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return WritableLocked(area, std::move(document));
	}

	Json UserDataStore::WritableLocked(const std::string& area, Json document) const
	{
		const UserDataArea* found = FindUserDataArea(area);
		if (!document.is_object())
			document = Json::object();
		// The required keys are always there, so every file written validates against its schema.
		const Json defaults = UserDataDefaults(area);
		for (auto item = defaults.begin(); item != defaults.end(); ++item)
			if (!document.contains(item.key()))
				document[item.key()] = item.value();
		document["$schema"] = SchemaId(found != nullptr ? found->kind : area);
		document["version"] = kUserDataVersion;
		return Scrubbed(std::move(document));
	}

	Json UserDataStore::Scrubbed(Json value) const
	{
		if (secrets.empty())
			return value;
		if (value.is_string())
		{
			const std::string& text = value.get_ref<const std::string&>();
			for (const std::string& secret : secrets)
				if (text.find(secret) != std::string::npos)
					return "[removed: a secret]";
			return value;
		}
		if (value.is_array())
		{
			for (Json& item : value)
				item = Scrubbed(std::move(item));
			return value;
		}
		if (value.is_object())
		{
			Json cleaned = Json::object();
			for (auto item = value.begin(); item != value.end(); ++item)
			{
				std::string key = item.key();
				for (const std::string& secret : secrets)
					if (key.find(secret) != std::string::npos)
						key = "[removed: a secret]";
				cleaned[key] = Scrubbed(item.value());
			}
			return cleaned;
		}
		return value;
	}
}

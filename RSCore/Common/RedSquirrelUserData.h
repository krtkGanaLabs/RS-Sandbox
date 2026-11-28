#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// What the person made and set, kept as plain files so a crash, a log off or a new database loses none of it:
	// one JSON file per area in DefaultDataFolder()/UserData, each naming its schema ("$schema") and "version".
	// Never secrets: keys and tokens stay in the SecretStore, and any value guarded as secret is cut before a write.
	struct UserDataArea
	{
		std::string name;          // "settings"
		std::string file;          // "settings.json"
		std::string kind;          // the schema kind: rs-schema/<kind>.schema.json
		std::string description;
	};

	const std::vector<UserDataArea>& UserDataAreas();
	const UserDataArea* FindUserDataArea(const std::string& name);
	// What an area holds when nothing was saved yet: its required keys, empty.
	nlohmann::json UserDataDefaults(const std::string& area);
	constexpr int kUserDataVersion = 1;

	std::filesystem::path UserDataFolder();   // DefaultDataFolder() / "UserData"

	// Writes name.tmp, flushes it to the disk, keeps the previous good copy as name.bak and moves the new one over.
	// A crash at any point leaves the old file, the .bak or the new one, never half a file under the name.
	bool WriteFileAtomic(const std::filesystem::path& file, const std::string& text, std::string& error, bool keepBackup = true, bool durable = true);
	// durable = false skips the flush to the disk (the rename stays atomic): for files written again after every step, where a lost last write costs nothing.
	// The file's JSON; when it is missing or unreadable (cut short by a crash), its .bak; nothing when neither reads.
	std::optional<nlohmann::json> ReadJsonWithBackup(const std::filesystem::path& file, bool* usedBackup = nullptr);

	// The areas in memory, saved when dirty: every 30 s (SaveIfDue, once a frame) and at exit (SaveAll). Thread-safe.
	class UserDataStore
	{
	public:
		static UserDataStore& Instance();   // the app's; tests make their own
		UserDataStore() = default;
		~UserDataStore();
		UserDataStore(const UserDataStore&) = delete;
		UserDataStore& operator=(const UserDataStore&) = delete;

		// Loads every area from the folder (falling back to .bak) and writes the schemas next to them.
		void Open(const std::filesystem::path& folder);
		bool IsOpen() const;
		// What Open found unreadable (one sentence per file; the file itself stays beside as name.bad). Handed over once, then empty.
		std::vector<std::string> TakeOpenProblems();
		std::filesystem::path Folder() const;
		std::filesystem::path FileOf(const std::string& area) const;

		// The area's document (an object; "$schema" and "version" included), or an empty object.
		nlohmann::json Get(const std::string& area) const;
		nlohmann::json Value(const std::string& area, const std::string& key) const;
		// A value deeper down, {"repositories", repoId}: null when any step is missing or not an object.
		nlohmann::json At(const std::string& area, const std::vector<std::string>& path) const;
		// Sets a value deeper down, making the objects on the way.
		void SetAt(const std::string& area, const std::vector<std::string>& path, nlohmann::json value);
		void Put(const std::string& area, nlohmann::json document);
		void SetValue(const std::string& area, const std::string& key, nlohmann::json value);
		// Changes the document in place; marks it dirty only when it really changed.
		void Update(const std::string& area, const std::function<void(nlohmann::json&)>& change);

		void SaveIfDue(std::chrono::seconds every = std::chrono::seconds(30));
		bool SaveAll();   // every dirty area now; false when one could not be written
		bool Save(const std::string& area);
		// Saves one area now when it changed; true when there was nothing to write.
		bool SaveIfDirty(const std::string& area);
		bool Dirty() const;
		std::string LastSaved() const;   // "saved 12 s ago", for a status line

		// A key or token: never written, wherever it turns up (a prompt, a setting, a suite). Kept in memory only.
		void GuardSecret(const std::string& secret);
		// The document as it would be written: $schema and version set, guarded secrets cut out.
		nlohmann::json ForWriting(const std::string& area, nlohmann::json document) const;

	private:
		void SaverLoop();   // the owner thread of the autosave: waits for a request, then SaveAll
		bool SaveArea(const std::string& area);     // copies under `mutex`, writes without it; call with writeMutex held
		nlohmann::json WritableLocked(const std::string& area, nlohmann::json document) const;
		nlohmann::json Scrubbed(nlohmann::json value) const;

		mutable std::mutex mutex;
		std::mutex writeMutex;   // one writer at a time; taken before `mutex`
		std::thread saver;       // one owner thread for every autosave of SaveIfDue; started by the first one
		std::condition_variable saverWake;   // with `mutex`
		bool saveRequested = false;          // under `mutex`
		bool saverStopping = false;          // under `mutex`
		std::filesystem::path folder;
		std::map<std::string, nlohmann::json> documents;
		std::set<std::string> dirty;
		std::vector<std::string> openProblems;   // under `mutex`; see TakeOpenProblems
		std::vector<std::string> secrets;
		std::chrono::steady_clock::time_point savedAt{};
		std::chrono::steady_clock::time_point lastTry{};
	};
}

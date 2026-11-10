#pragma once

#include <optional>
#include <string>

namespace redsquirrel
{
	// Keys and tokens for connections. On Windows they go to Credential Manager (encrypted with the user's login);
	// elsewhere they stay in memory for this session only, never in a file. UI thread.
	class SecretStore
	{
	public:
		static bool Persistent();   // true when secrets survive a restart (Windows)
		static bool Save(const std::string& name, const std::string& secret);
		static std::optional<std::string> Load(const std::string& name);
		static void Remove(const std::string& name);
		// What the UI may show: "set · ends 4f" (two characters at most, none for a short secret) or empty when unset.
		static std::string Hint(const std::string& name);
	};

	// Lowers the calling thread to below-normal priority, for background work that should not slow the UI or APACE.
	void LowerCurrentThreadPriority();
}

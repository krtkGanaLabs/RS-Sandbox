#pragma once

#include <optional>
#include <string>

namespace redsquirrel
{
	// Per-user secrets in Windows Credential Manager (encrypted with the user's login).
	// Stored under "RedSquirrel/<name>". On other platforms nothing is stored.
	class RedSquirrelCredentials
	{
	public:
		static bool Store(const std::string& name, const std::string& secret);
		static std::optional<std::string> Load(const std::string& name);
		static bool Remove(const std::string& name);
	};
}

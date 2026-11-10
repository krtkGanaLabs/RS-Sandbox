#include "RedSquirrelSecretStore.h"

#include <algorithm>
#include <map>

#include "RedSquirrelCredentials.h"
#include "RedSquirrelUserData.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace redsquirrel
{
	namespace
	{
		// Without Credential Manager: the secrets of this session, gone when the app closes.
		std::map<std::string, std::string>& SessionSecrets()
		{
			static std::map<std::string, std::string> secrets;
			return secrets;
		}

		// Only the hints, so drawing a frame never reads Credential Manager.
		std::map<std::string, std::string>& Hints()
		{
			static std::map<std::string, std::string> hints;
			return hints;
		}

		std::string HintFor(const std::string& secret)
		{
			if (secret.empty())
				return {};
			if (secret.size() < 8)
				return "set";   // too short to show any of it
			return ("set · ends " + secret.substr(secret.size() - 2));
		}

		void Wipe(std::string& secret)
		{
			std::fill(secret.begin(), secret.end(), '\0');
			secret.clear();
		}
	}

	bool SecretStore::Persistent()
	{
#ifdef _WIN32
		return true;
#else
		return false;
#endif
	}

	bool SecretStore::Save(const std::string& name, const std::string& secret)
	{
		if (name.empty() || secret.empty())
			return false;
		UserDataStore::Instance().GuardSecret(secret);   // whatever else is saved, this value never reaches a file
		if (Persistent())
		{
			if (!RedSquirrelCredentials::Store(name, secret))
				return false;
		}
		else
		{
			std::string& kept = SessionSecrets()[name];
			Wipe(kept);
			kept = secret;
		}
		Hints()[name] = HintFor(secret);
		return true;
	}

	std::optional<std::string> SecretStore::Load(const std::string& name)
	{
		if (Persistent())
		{
			std::optional<std::string> stored = RedSquirrelCredentials::Load(name);
			if (stored)
				UserDataStore::Instance().GuardSecret(*stored);
			return stored;
		}
		const auto found = SessionSecrets().find(name);
		if (found == SessionSecrets().end())
			return std::nullopt;
		return found->second;
	}

	void SecretStore::Remove(const std::string& name)
	{
		if (Persistent())
			RedSquirrelCredentials::Remove(name);
		else if (const auto found = SessionSecrets().find(name); found != SessionSecrets().end())
		{
			Wipe(found->second);
			SessionSecrets().erase(found);
		}
		Hints()[name].clear();
	}

	std::string SecretStore::Hint(const std::string& name)
	{
		const auto found = Hints().find(name);
		if (found != Hints().end())
			return found->second;
		std::optional<std::string> secret = Load(name);
		std::string hint = secret ? HintFor(*secret) : std::string();
		if (secret)
			Wipe(*secret);
		Hints()[name] = hint;
		return hint;
	}

	void LowerCurrentThreadPriority()
	{
#ifdef _WIN32
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__linux__)
		// On Linux the nice value is per thread: 10 is "below normal" without starving it.
		setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
	}
}

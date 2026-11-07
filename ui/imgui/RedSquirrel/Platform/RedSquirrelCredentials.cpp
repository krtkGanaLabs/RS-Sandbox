#include "RedSquirrelCredentials.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincred.h>
#pragma comment(lib, "Advapi32.lib")
#endif

namespace redsquirrel
{
#ifdef _WIN32
	namespace
	{
		std::wstring TargetName(const std::string& name)
		{
			const std::string full = "RedSquirrel/" + name;
			const int length = MultiByteToWideChar(CP_UTF8, 0, full.c_str(), -1, nullptr, 0);
			std::wstring wide(static_cast<size_t>(length > 0 ? length - 1 : 0), L'\0');
			if (length > 1)
				MultiByteToWideChar(CP_UTF8, 0, full.c_str(), -1, wide.data(), length);
			return wide;
		}
	}

	bool RedSquirrelCredentials::Store(const std::string& name, const std::string& secret)
	{
		std::wstring target = TargetName(name);
		CREDENTIALW credential{};
		credential.Type = CRED_TYPE_GENERIC;
		credential.TargetName = target.data();
		credential.CredentialBlobSize = static_cast<DWORD>(secret.size());
		credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(secret.data()));
		credential.Persist = CRED_PERSIST_LOCAL_MACHINE;   // this user, this machine; not roamed
		return (CredWriteW(&credential, 0) == TRUE);
	}

	std::optional<std::string> RedSquirrelCredentials::Load(const std::string& name)
	{
		PCREDENTIALW credential = nullptr;
		if (CredReadW(TargetName(name).c_str(), CRED_TYPE_GENERIC, 0, &credential) != TRUE)
			return std::nullopt;
		std::string secret(reinterpret_cast<const char*>(credential->CredentialBlob), credential->CredentialBlobSize);
		CredFree(credential);
		return secret;
	}

	bool RedSquirrelCredentials::Remove(const std::string& name)
	{
		return (CredDeleteW(TargetName(name).c_str(), CRED_TYPE_GENERIC, 0) == TRUE);
	}
#else
	bool RedSquirrelCredentials::Store(const std::string&, const std::string&) { return false; }
	std::optional<std::string> RedSquirrelCredentials::Load(const std::string&) { return std::nullopt; }
	bool RedSquirrelCredentials::Remove(const std::string&) { return false; }
#endif
}

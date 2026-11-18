#pragma once

// The signed-in ADO reader on Windows: a hidden Edge WebView2 with its own profile, signed in with the
// Windows account (single sign-on). It opens a bare API address of the organisation, so no ADO page
// script runs, and reads with one fixed script: fetch(), GET only, same origin, redirects refused.
// Built only with the WebView2 SDK in third_party/webview2 (RS_HAVE_WEBVIEW2); without it Start gives
// null and ADO sync says the reader is not built.

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

#include "RedSquirrelAdo.h"

namespace redsquirrel::ado
{
	bool AdoWebReaderBuilt();

	// The reader's rules, pure and always compiled so tests cover them on every build.
	// AllowedNavigation: https on dev.azure.com or a Microsoft sign-in host (or about:blank); also applied to every redirect.
	bool AllowedNavigation(const std::string& uri);
	// The error for a read that answered something other than 200: 3xx is "signed out", never data.
	std::string ReasonForStatus(int status);

	class AdoWebReader
	{
	public:
		// Starts the browser for one organisation; the profile (cookies) lives in profileFolder.
		static std::shared_ptr<AdoWebReader> Start(const std::filesystem::path& profileFolder, const std::string& organisation);
		~AdoWebReader();
		AdoWebReader(const AdoWebReader&) = delete;
		AdoWebReader& operator=(const AdoWebReader&) = delete;

		FetchReply Fetch(const std::string& url);   // any thread; waits at most 30 s, and gives up with "stopped" within ~20 ms once FetchCancelled()
		bool SignedIn() const;
		void ShowSignIn();   // a window for a person to sign in; it hides itself once back on dev.azure.com
		void SignOut();      // clears the profile's cookies and storage

		struct Impl;

	private:
		explicit AdoWebReader(std::unique_ptr<Impl> impl);
		std::unique_ptr<Impl> impl;
	};

	// Who reads for the sync: set from the UI thread (started, or dropped when sync is off), read by the
	// sync's worker. A worker keeps its own reference while a call runs.
	class AdoReaderHolder
	{
	public:
		void Set(std::shared_ptr<AdoWebReader> reader);
		std::shared_ptr<AdoWebReader> Get() const;

	private:
		mutable std::mutex mutex;
		std::shared_ptr<AdoWebReader> reader;
	};

	// The sync's fetch through whatever reader the holder has; null when this build has no reader.
	AdoFetch FetchThrough(std::shared_ptr<AdoReaderHolder> holder);
}

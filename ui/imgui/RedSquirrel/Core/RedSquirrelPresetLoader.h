#pragma once

#include <filesystem>
#include <memory>

#include "RedSquirrelAsyncSnapshot.h"
#include "RedSquirrelCoreSession.h"
#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	// The flow presets of the open repository, read on a worker (the folders, index.json). UI thread, like the
	// session. Library() never waits: it is null while the presets are read, then the library; LibraryNow() waits for
	// the worker, for an action a person or a script just asked for that needs the answer at once.
	class PresetLoader
	{
	public:
		// Null without an open repository and while the presets are being read. *switched is set when this call saw a
		// different repository than the last one (the caller drops what it kept for the old one).
		FlowPresetLibrary* Library(RedSquirrelCoreSession& session, bool* switched = nullptr)
		{
			if (switched != nullptr)
				*switched = false;
			if (!session.IsOpen())
				return nullptr;
			if (requestedFor != session.Root())
			{
				requestedFor = session.Root();
				held.reset();
				if (switched != nullptr)
					*switched = true;
				Reload(session);
			}
			Adopt();
			return (held != nullptr ? held->library.get() : nullptr);
		}

		FlowPresetLibrary* LibraryNow(RedSquirrelCoreSession& session)
		{
			FlowPresetLibrary* library = Library(session);
			if (library == nullptr && session.IsOpen())
			{
				load.Wait();
				Adopt();
				library = (held != nullptr ? held->library.get() : nullptr);
			}
			return library;
		}

		// Reads the folders again on a worker; the old presets show until the new ones are there.
		void Reload(RedSquirrelCoreSession& session)
		{
			requestedFor = session.Root();
			load.Request([registry = session.SharedRegistry(), root = requestedFor]
			{
				auto holder = std::make_shared<Holder>();
				holder->registry = registry;
				holder->root = root;
				holder->library = std::make_shared<FlowPresetLibrary>(*registry, PresetFolders(root), FeedbackFile(UserDataFolder()));
				return std::shared_ptr<const Holder>(holder);
			});
		}

		bool Loading(const RedSquirrelCoreSession& session) const { return (session.IsOpen() && held == nullptr); }
		// The library in use as a shared pointer, for a worker that must outlive the next switch of repository.
		std::shared_ptr<FlowPresetLibrary> Shared() const { return (held != nullptr ? held->library : nullptr); }

	private:
		struct Holder
		{
			std::shared_ptr<const FlowRegistry> registry;   // the library points into it
			std::shared_ptr<FlowPresetLibrary> library;
			std::filesystem::path root;
		};

		void Adopt()
		{
			if (load.Version() == seen)
				return;
			seen = load.Version();
			if (const std::shared_ptr<const Holder> loaded = load.Get(); loaded != nullptr && loaded->root == requestedFor)
				held = loaded;
		}

		AsyncSnapshot<Holder> load;
		std::shared_ptr<const Holder> held;
		std::filesystem::path requestedFor;
		std::uint64_t seen = 0;
	};
}

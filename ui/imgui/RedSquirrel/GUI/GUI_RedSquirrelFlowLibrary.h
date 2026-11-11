#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelCoreSession.h"
#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// The Flows place's Library: the ready-made flows (presets) by section, with a tag filter and a search. Each shows
	// what it is for, its status (beta, ready, or future with what it still needs), whether it needs a model, and the
	// tester's rating and note. Open, Dry run and Run are handed to the editor (TakeRequest); a future preset is shown
	// greyed with what it needs and cannot be opened to run.
	class GUI_RedSquirrelFlowLibrary
	{
	public:
		explicit GUI_RedSquirrelFlowLibrary(RedSquirrelCoreSession& session) : session(session) {}

		void Draw(const RedSquirrelTheme& theme);

		enum class Request { None, Open, DryRun, Run };
		// What a button asked for since the last call, with the preset's id; false when nothing was asked.
		bool TakeRequest(Request& what, std::string& id);
		FlowPresetLibrary* Library();   // for the open repository, made on first use; null without a repository

		// The library's sections as shown: the shipped ones, then "Flow pack" for every section the pack brought.
		static std::string ShownSection(const std::string& section);
		// "beta", "ready" or "future: make_context, findings".
		static std::string StatusOf(const PresetEntry& entry);
		static bool IsFuture(const PresetEntry& entry) { return (entry.stage == "future"); }
		// What a future preset still needs ("make_context, findings"), from its future:<what> tags.
		static std::string NeedsOf(const PresetEntry& entry);
		// Offline only the presets without a model step run for real; connected, every preset that is not future.
		static bool Runnable(const PresetEntry& entry, bool connected);

		// ui actions and state.
		void SetSection(const std::string& shown) { section = shown; }
		void SetTag(const std::string& name) { tag = name; }
		void SetSearch(const std::string& text) { search = text; }
		const std::string& Section() const { return section; }
		const std::string& Tag() const { return tag; }
		const std::string& Search() const { return search; }
		std::vector<PresetEntry> Shown();   // the presets the filters let through, in library order
		std::string Rate(const std::string& id, int rating, const std::string& note);   // empty when saved, else why not
		std::string Ask(Request what, const std::string& id);                          // as the buttons do; empty when asked

	private:
		bool Matches(const PresetEntry& entry) const;
		void DrawCard(const RedSquirrelTheme& theme, const PresetEntry& entry, bool connected);

		RedSquirrelCoreSession& session;
		std::unique_ptr<FlowPresetLibrary> library;
		std::filesystem::path libraryFor;   // the repository root the library was made for
		std::string section;                // "" all, else a shown section
		std::string tag;                    // "" any
		std::string search;
		std::map<std::string, std::string> noteDrafts;   // by preset id, while a note is edited
		std::string notice;
		bool noticeWarns = false;
		Request pending = Request::None;
		std::string pendingId;
	};
}

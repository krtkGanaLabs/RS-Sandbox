#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	namespace drey
	{
		class DreyFeed;
	}

	// The window of HTML cards an agent sends with ui/show_html, drawn by Drey (beta): free layout and SVG
	// pictures that rs-html pages leave out. rs-html pages stay on the Atlas grid.
	// Built without Drey (REDSQUIRREL_WITH_DREY off), Show only says so.
	class GUI_RedSquirrelHtmlCards
	{
	public:
		GUI_RedSquirrelHtmlCards();
		~GUI_RedSquirrelHtmlCards();

		void SetCodeFont(ImFont* font) { codeFont = font; }
		// A link in a card: a repository file opens in the code view, anything else as an Atlas page key.
		void SetOpenLink(std::function<void(const std::string& link)> opener) { openLink = std::move(opener); }

		// On the UI thread. html wins over file; file is repository-relative and must stay inside root.
		// Returns false, with the reason in error, when nothing could be shown.
		bool Show(const std::filesystem::path& root, const std::string& title, const std::string& html, const std::string& file,
			const std::string& source, std::string& error);

		void Draw(const RedSquirrelTheme& theme);
		bool open = false;

	private:
		void MakeFeed(const std::filesystem::path& root);

		std::unique_ptr<drey::DreyFeed> feed;
		std::filesystem::path feedRoot;
		ImFont* codeFont = nullptr;
		std::function<void(const std::string&)> openLink;
	};
}

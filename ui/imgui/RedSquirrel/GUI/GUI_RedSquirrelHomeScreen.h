#pragma once

#include <array>
#include <functional>
#include <string>
#include <vector>

#include "GUI_RedSquirrelMascot.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// What the Home screen offers to open: a repository, a recent piece of work, a place.
	struct HomeRepository
	{
		std::string id;
		std::string name;
		std::string detail;   // "1523 files · indexed today"
		bool current = false;
	};

	struct HomeActions
	{
		std::function<void(const std::string&)> find;           // a class, function or file name: opens it in the Atlas
		std::function<void(const std::string&)> openRepository;  // by id
		std::function<void(const std::string&)> openKey;         // a recent item's key
		std::function<void(int)> openPlace;                      // 0 Atlas, 1 PR, 2 Memory
		std::function<void()> openFlows;
		std::function<void()> addRepository;
		std::function<void()> startChat;   // connected only: back to the chat in the centre
	};

	// The app's start page, shown on every launch and by the Home button: the squirrel in the middle, then one card
	// made for this person, with the search, their repositories and where they left off. The Atlas, PR and Memory keep
	// their own first views; this is where a session begins. UI thread only.
	class GUI_RedSquirrelHomeScreen
	{
	public:
		void Draw(const RedSquirrelTheme& theme, const std::vector<HomeRepository>& repositories, const HomeActions& actions,
			MascotMood mood, bool* open);

	private:
		GUI_RedSquirrelMascot mascot;
		std::array<char, 256> query{};
	};
}

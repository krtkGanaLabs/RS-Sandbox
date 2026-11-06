#pragma once

#include <array>
#include <string>
#include <vector>

#include "GUI_RedSquirrelWidgets.h"
#include "RedSquirrelBridge.h"

namespace redsquirrel
{
	struct ProviderRow
	{
		std::string name;
		std::string kind;
		std::string baseUrl;
		std::string apiKeyEnv;
		bool hasKey = false;
		std::array<char, 256> keyInput{};
	};

	struct ModelRow
	{
		std::string profile;
		std::string target;
		StatusState state = StatusState::Unchecked;
		std::string error;
	};

	struct AppearanceSettings
	{
		bool followHostAccent = false;
		bool showMascot = true;
		bool reduceMotion = false;
	};

	// Providers, keys, model checks and appearance. UI thread only; all work goes
	// through the bridge and comes back as events.
	class GUI_RedSquirrelSettings
	{
	public:
		explicit GUI_RedSquirrelSettings(RedSquirrelBridge& bridge);

		// Requests providers and models; saved keys are handed over once providers arrive.
		void Start();
		void Open() { isOpen = true; }
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);

		const AppearanceSettings& Appearance() const { return appearance; }
		const std::vector<ModelRow>& Models() const { return models; }

	private:
		void DrawModels(const RedSquirrelTheme& theme);
		void DrawKeys(const RedSquirrelTheme& theme);
		void DrawAppearance();
		void HandOverSavedKeys();

		RedSquirrelBridge& bridge;
		bool isOpen = false;
		bool savedKeysHandedOver = false;
		std::vector<ProviderRow> providers;
		std::vector<ModelRow> models;
		AppearanceSettings appearance;
		std::string lastMessage;
	};
}

#pragma once

#include <atomic>
#include <memory>
#include <mutex>

#include "GUI_RedSquirrelUiCall.h"
#include <array>
#include <functional>
#include <map>
#include <filesystem>
#include <string>
#include <vector>

#include "GUI_RedSquirrelWidgets.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelApaceRunner.h"
#include "GUI_RedSquirrelApaceLink.h"   // empty without the APACE link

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

	// One model as the Models tab edits it, saved as a whole list.
	struct ProviderEdit
	{
		std::array<char, 64> name{};
		int kind = 0;                    // index into the kind names: Claude, chat completions, M365 Copilot
		std::array<char, 256> baseUrl{};
		std::array<char, 128> model{};
		std::array<char, 64> apiKeyEnv{};
		bool tools = true;
		Json kept;                       // the row as loaded, so settings the table does not show survive a save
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
		bool crispLook = true;   // look in ui.toml: crisp (the default for now) or classic
		bool lightTheme = false;   // the standalone app's colours: dark (the default) or light
		bool placeColours = true;  // each place its own accent (Atlas teal, PR violet, ...); off: the squirrel's copper everywhere
	};

	// Providers, connections and keys, performance, model checks and appearance. UI thread only; all work goes
	// through the bridge and comes back as events.
	class GUI_RedSquirrelSettings
	{
	public:
		explicit GUI_RedSquirrelSettings(RedSquirrelBridge& bridge);

		// Requests providers and models; saved keys are handed over once providers arrive.
		void Start();
		// Appearance lives in the same ui.toml the theme reads; changes are saved at once.
		void SetAppearanceFile(std::filesystem::path path);
		static constexpr int kConnectionsSection = 1;
		static constexpr int kModeSection = 6;
		static constexpr int kPerformanceSection = 7;
		static constexpr int kDataSection = 8;
		static constexpr int kAgentsSection = 9;
		static constexpr int kRunApaceSection = 10;
		static constexpr int kAboutSection = 11;
		// The "Build features" block shown on the About page and printed by `rs about`; read by the ui state for the click scripts.
		std::string AboutText() const;
		void Open() { isOpen = true; }
		bool IsOpen() const { return isOpen; }
		void Close() { isOpen = false; }
		// The dock node it opens in: the reader's place, so Settings is a page like the Atlas, not a window on top.
		void SetDockTarget(unsigned int dockId) { dockTarget = dockId; }
		void OpenAt(int page) { section = (page >= 0 && page < 12) ? page : kModeSection; isOpen = true; }   // 12 pages; never index past the names
		void SetUiCall(UiCall call) { uiCall = std::move(call); }
		// Called after the recorded Azure DevOps folder changed: the session opens Azure DevOps again from the settings.
		void SetAdoReplayChanged(std::function<void()> changed) { adoReplayChanged = std::move(changed); }
		// The setting ado_replay_folder (empty: the real sync), also the settings.set_ado_replay_folder action. The problem, empty when it is saved.
		std::string SetAdoReplayFolder(const std::string& folder);
		int Section() const { return section; }
		std::string ExportSettings(const std::filesystem::path& file);   // the notice (also shown on the page)
		std::string ImportSettings(const std::filesystem::path& file);
		static std::filesystem::path DefaultSettingsFile();
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);
		void HandleEvent(const Event& event);

		const AppearanceSettings& Appearance() const { return appearance; }
		const std::vector<ModelRow>& Models() const { return models; }

	private:
		UiCall uiCall;   // the section list runs settings.open through it
		std::function<void()> adoReplayChanged;
		void DrawAdoReplayFolderRow(const RedSquirrelTheme& theme);
		void DrawMode(const RedSquirrelTheme& theme);
		void DrawAgents(const RedSquirrelTheme& theme);
		// Run APACE: the one APACE program (an .exe), Run and Stop, its log; and Allow scripts. The runner works on its own thread;
		// Run and Stop are posted to UiBackground, and the page only draws what the runner reports.
		void DrawRunApace(const RedSquirrelTheme& theme);
		struct ApaceNotice
		{
			std::mutex mutex;
			std::string text;               // why Run was refused, shown under the buttons
			std::atomic<bool> requested{ false };   // Run was clicked and has not been answered yet
		};
#ifdef REDSQUIRREL_WITH_APACE_LINK
		std::shared_ptr<ApaceRunner> apaceRunner = GUI_RedSquirrelApaceLink::Instance().Runner();   // one runner for Settings and the link
#else
		std::shared_ptr<ApaceRunner> apaceRunner = std::make_shared<ApaceRunner>();
#endif
		std::shared_ptr<ApaceNotice> apaceNotice = std::make_shared<ApaceNotice>();
		std::array<char, 512> apaceProgram{};
		std::array<char, 512> apaceWorkspace{};   // Settings > APACE workspace folder: where the program runs; empty for the default
		bool apaceLoaded = false;
		bool apaceLoading = false;   // the two fields are being read from the settings file
		// The folder beside the program that looks like its workspace, looked up in the background; the page asks before using it.
		struct ApaceSuggestion
		{
			std::mutex mutex;
			std::string program;   // the program the lookup was for
			std::string folder;    // empty: nothing to suggest
			std::atomic<bool> pending{ false };
		};
		std::shared_ptr<ApaceSuggestion> apaceSuggestion = std::make_shared<ApaceSuggestion>();
		std::array<char, 16> apacePort{};   // Settings > APACE link port, only drawn in a build with the link
		unsigned long long apaceShownRevision = ~0ull;
		ApaceRunner::Snapshot apaceShown;
		bool apaceStickToEnd = true;
	public:
		// For the ui state and the click scripts (apace_status, apace_exit, scripts_allowed ...).
		Json ApaceStateJson() const;
		// Test hook (apace.use_test_program): sets the APACE program as if it was typed.
		void SetApaceProgram(const std::string& path);
		// Settings > Run APACE as a call (the Run button and the Log tab's My runs): the program is the one set there. "" when the start was posted
		// (it runs off the UI thread), else why not. ApaceProgram() is that setting, read from memory.
		std::string StartApace();
		std::string ApaceProgram() const;
	private:
		std::function<std::string()> repositoryFolder;
		void DrawModels(const RedSquirrelTheme& theme);
		void SaveModels();
		// Connections and keys: Azure DevOps, GitHub, OneDrive, the model endpoints, and the licence line.
		void DrawConnections(const RedSquirrelTheme& theme);
		void DrawConnectionEditor(const RedSquirrelTheme& theme);
		// A masked field for one secret; what is stored shows only as "set · ends 4f". The typed text is wiped once saved.
		void DrawSecretField(const RedSquirrelTheme& theme, const char* id, const std::string& name, const char* hint,
			char* typed, std::size_t size, const std::string& apiKeyEnv = {});
		void DrawPerformance(const RedSquirrelTheme& theme);
		// Your data: the UserData folder and its files, Export settings and Import settings (never a key or token).
		void DrawData(const RedSquirrelTheme& theme);
		void DrawAbout(const RedSquirrelTheme& theme);
		std::array<char, 1024> settingsFile{};
		std::string dataNotice;
		bool dataNoticeWarns = false;
		// Export pack / Import pack: the open repository's index and Atlas texts in one file for the team. Both run on the
		// TaskHub; the page reads what they said from here (the job may end after the page is gone, so it is shared).
		struct PackNotice
		{
			std::mutex mutex;
			std::string text;
			bool warns = false;
			bool busy = false;
			std::string confirmFile;   // checked and waiting for "Import it": where it is
			std::string confirmText;   // what the person confirms: its source, commit and hash
		};
		std::shared_ptr<PackNotice> packNotice = std::make_shared<PackNotice>();
		std::array<char, 1024> packFile{};
		std::string packFor;   // the repository the path was filled in for
		void DrawPack(const RedSquirrelTheme& theme);
	public:
		// The settings.pack_export / settings.pack_import actions and the two buttons; the answer says what started.
		std::string ExportPack(const std::filesystem::path& file);
		// Import pack checks the file first (repository, versions, hash) and asks; ConfirmImportPack then imports it.
		std::string ImportPack(const std::filesystem::path& file);
		std::string ConfirmImportPack();
	private:
		void DrawAppearance(const RedSquirrelTheme& theme);
		void DrawUsage(const RedSquirrelTheme& theme);
		// The Usage page: tokens per day and per client this week, read from the activity log when the page opens.
		struct UsageDay
		{
			std::string day;
			long long input = 0;
			long long output = 0;
			long long cacheRead = 0;
			int runs = 0;
		};
		std::vector<UsageDay> usageDays;
		std::vector<std::pair<std::string, long long>> usageByClient;
		bool usageRead = false;
		void DrawChanges(const RedSquirrelTheme& theme);
		void DrawLocalModel(const RedSquirrelTheme& theme);
	public:
		// The Local model page reads its fields again from the saved settings (the walk's model.fake_server writes them).
		void ReloadLocalModel() { localModel.loaded = false; }
		// How AnswerEval answers a question while the model is off: the rule-based path.
		// The folder of the open repository, for the command line of the MCP card (empty: none open).
		void SetRepositoryFolder(std::function<std::string()> folder) { repositoryFolder = std::move(folder); }
		// What the Agents page shows, for the ui state: whether the MCP server is on and the exact command line.
		std::string McpCommandLine() const;
		void SetRulesAnswer(std::function<std::string(const std::string&)> answer) { rulesAnswer = std::move(answer); }
	private:
		struct LocalModelEdit
		{
			std::array<char, 512> program{};
			std::array<char, 512> model{};
			bool useGpu = true;
			int context = 8192;
			int threads = 0;
			int port = 8080;
			std::array<char, 80> sha256{};
			std::string host = "127.0.0.1";   // kept as saved; the manager refuses a host that is not this PC
			bool loaded = false;
		};
		LocalModelEdit localModel;
		std::string localModelMessage;
		std::function<std::string(const std::string&)> rulesAnswer;   // the rule-based answer as text, for AnswerEval when the model is off
		void DrawAnswerEval(const RedSquirrelTheme& theme);
		void SaveAppearance();
		void HandOverSavedKeys();

		RedSquirrelBridge& bridge;
		bool isOpen = false;
		unsigned int dockTarget = 0;
		int section = kModeSection;   // the page shown: models, connections and keys, local model, changes, appearance, usage, mode, performance
		bool savedKeysHandedOver = false;
		std::vector<ProviderRow> providers;
		std::vector<ProviderEdit> edits;   // the Models tab, filled from the providers
		bool editsChanged = false;
		std::vector<ModelRow> models;
		AppearanceSettings appearance;
		std::filesystem::path appearanceFile;
		std::string lastMessage;
		std::string connectionOpen;                              // the connection whose editor shows under the table
		std::map<std::string, std::array<char, 256>> secretInputs;   // typed, not yet saved; wiped on save
		std::array<char, 128> libraryName{};
		std::array<char, 512> libraryFolder{};
	};
}

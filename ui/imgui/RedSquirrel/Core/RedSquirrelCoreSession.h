#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "RSCore.h"
#include "RedSquirrelChatService.h"
#include "RedSquirrelCodeCommands.h"
#include "RedSquirrelFlowLibrary.h"

namespace redsquirrel
{
	// What the UI holds for the open repository: RSCore, the code commands, the flows, the models
	// and the chat. Opening another repository replaces all of it. No ImGui, UI thread only; the
	// chat service it hands out may be used from any thread.
	class RedSquirrelCoreSession
	{
	public:
		RedSquirrelCoreSession() = default;
		~RedSquirrelCoreSession();
		RedSquirrelCoreSession(const RedSquirrelCoreSession&) = delete;
		RedSquirrelCoreSession& operator=(const RedSquirrelCoreSession&) = delete;

		// Starts RSCore when the host has not, opens the folder as a repository and keeps its index
		// up to date in the background. The settings are used only when this starts RSCore.
		bool Open(const std::filesystem::path& root, std::string& error, const CoreSettings& settings = {});
		void Close();
		bool IsOpen() const { return chat != nullptr; }

		const std::string& RepositoryId() const { return repository.id; }
		const std::filesystem::path& Root() const { return root; }
		ChatService& Chat() { return *chat; }
		ConversationStore& Conversations() { return RSCore::Instance().Conversations(); }
		const CommandRegistry& Commands() const { return *commands; }
		std::vector<FlowEntry> Flows() const { return flows->List(); }
		std::vector<std::string> ProviderNames() const;

	private:
		bool startedCore = false;
		RepositoryRecord repository;
		std::filesystem::path root;
		// Destroyed bottom up: the chat stops its runs before the tools and models they use go away.
		std::unique_ptr<CodeSearch> search;
		std::unique_ptr<GraphQueries> graph;
		std::unique_ptr<CommandRegistry> commands;
		std::shared_ptr<ToolRegistry> tools;
		std::unique_ptr<FlowRegistry> registry;
		std::unique_ptr<FlowLibrary> flows;
		std::vector<std::shared_ptr<const ChatProvider>> providers;
		std::unique_ptr<ChatService> chat;
	};
}

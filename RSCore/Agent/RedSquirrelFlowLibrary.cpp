#include "RedSquirrelFlowLibrary.h"

#include <algorithm>
#include <cctype>
#include <system_error>

#include "RedSquirrelDefaultFlows.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		void AddOrReplace(std::vector<FlowEntry>& entries, FlowEntry entry)
		{
			const auto same = std::find_if(entries.begin(), entries.end(), [&](const FlowEntry& known) { return known.name == entry.name; });
			if (same != entries.end())
				*same = std::move(entry);
			else
				entries.push_back(std::move(entry));
		}

		void AddFolder(const FlowRegistry& registry, const std::filesystem::path& folder, FlowOrigin origin, std::vector<FlowEntry>& entries)
		{
			std::error_code error;
			if (folder.empty() || !std::filesystem::is_directory(folder, error))
				return;
			std::vector<std::filesystem::path> files;
			for (const auto& item : std::filesystem::directory_iterator(folder, error))
				if (item.is_regular_file(error) && item.path().extension() == ".xml")
					files.push_back(item.path());
			std::sort(files.begin(), files.end());
			for (const std::filesystem::path& file : files)
			{
				const LoadedFlow loaded = LoadFlow(registry, file);
				if (!loaded.flow)
					continue;
				const std::string name = loaded.flow->name.empty() ? ToUtf8(file.stem()) : loaded.flow->name;
				AddOrReplace(entries, { name, loaded.flow->description, origin, file, FlowNeedsModel(*loaded.flow) });
			}
		}
	}

	bool FlowNeedsModel(const FlowGraph& flow)
	{
		return (std::any_of(flow.Nodes().begin(), flow.Nodes().end(), [](const auto& node) { return node->Type() == "NodeAgent"; }));
	}

	FlowLibrary::FlowLibrary(const FlowRegistry& registry, std::filesystem::path teamFolder, std::filesystem::path personalFolder)
		: registry(registry), teamFolder(std::move(teamFolder)), personalFolder(std::move(personalFolder))
	{
	}

	std::vector<FlowEntry> FlowLibrary::List() const
	{
		std::vector<FlowEntry> entries;
		for (const auto& make : { &MakeAskFlow, &MakeBuildFlow, &MakeReviewFlow, &MakeReviewPageFlow })
		{
			const std::unique_ptr<FlowGraph> flow = make(registry);
			entries.push_back({ flow->name, flow->description, FlowOrigin::BuiltIn, {}, FlowNeedsModel(*flow) });
		}
		AddFolder(registry, teamFolder, FlowOrigin::Team, entries);
		AddFolder(registry, personalFolder, FlowOrigin::Personal, entries);
		return entries;
	}

	std::unique_ptr<FlowGraph> FlowLibrary::Load(const std::string& name, std::vector<std::string>* warnings) const
	{
		for (const FlowEntry& entry : List())
		{
			if (entry.name != name)
				continue;
			if (entry.file.empty())
				return name == "Ask" ? MakeAskFlow(registry) : name == "Review" ? MakeReviewFlow(registry)
					: name == kReviewPageFlowName ? MakeReviewPageFlow(registry) : MakeBuildFlow(registry);
			LoadedFlow loaded = LoadFlow(registry, entry.file);
			if (warnings != nullptr)
				*warnings = std::move(loaded.warnings);
			if (loaded.flow && loaded.flow->name.empty())
				loaded.flow->name = name;
			return std::move(loaded.flow);
		}
		return nullptr;
	}

	std::string FlowLibrary::Save(const FlowGraph& flow, FlowOrigin where, std::filesystem::path* savedTo) const
	{
		if (where == FlowOrigin::BuiltIn)
			return "Built-in flows are saved as a personal or team copy";
		std::string stem;
		for (const char character : flow.name)
			stem += std::isalnum(static_cast<unsigned char>(character)) || character == '-' || character == '_' ? character : '_';
		if (stem.empty() || stem.find_first_not_of('_') == std::string::npos)
			return "Give the flow a name first";
		const std::filesystem::path folder = where == FlowOrigin::Team ? teamFolder : personalFolder;
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		const std::filesystem::path file = folder / (stem + ".xml");
		if (!SaveFlow(flow, file))
			return ("Could not write " + ToUtf8(file));
		if (savedTo != nullptr)
			*savedTo = file;
		return {};
	}
}

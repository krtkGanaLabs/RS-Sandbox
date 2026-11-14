#include "RedSquirrelFlowSpec.h"

#include <algorithm>
#include <array>

namespace redsquirrel
{
	// Filled in RedSquirrelFlowSpecTable.cpp.
	extern void RegisterBuiltInNodeSpecs(NodeSpecRegistry& registry);

	namespace
	{
		// The palette order; a category not listed here comes after these, by name.
		const std::array<const char*, 12> kCategoryOrder = { "Flow", "Logic", "Loop", "Data", "AI", "Agent", "Tools", "Human", "Tests", "APACE", "PR", "ADO" };

		std::size_t CategoryRank(const std::string& category)
		{
			for (std::size_t index = 0; index < kCategoryOrder.size(); ++index)
				if (category == kCategoryOrder[index])
					return index;
			return kCategoryOrder.size();
		}

		// How a type reads in a sentence: "a diff", "files", "text".
		std::string Phrase(PortType type)
		{
			switch (type)
			{
			case PortType::Text: return "text";
			case PortType::Files: return "files";
			case PortType::Findings: return "findings";
			case PortType::Json: return "json";
			default: return ("a " + std::string(PortTypeName(type)));
			}
		}

		bool IsPlural(PortType type)
		{
			return (type == PortType::Files || type == PortType::Findings);
		}
	}

	const char* PortTypeName(PortType type)
	{
		switch (type)
		{
		case PortType::Text: return "text";
		case PortType::Number: return "number";
		case PortType::Bool: return "bool";
		case PortType::List: return "list";
		case PortType::Files: return "files";
		case PortType::Diff: return "diff";
		case PortType::Findings: return "findings";
		case PortType::Json: return "json";
		case PortType::Any: break;
		}
		return "any";
	}

	PortType PortTypeFrom(const std::string& name)
	{
		for (const PortType type : { PortType::Text, PortType::Number, PortType::Bool, PortType::List, PortType::Files, PortType::Diff,
			PortType::Findings, PortType::Json })
			if (name == PortTypeName(type))
				return type;
		return PortType::Any;
	}

	bool PortsCompatible(PortType from, PortType to, std::string* why)
	{
		bool allowed = (from == to || from == PortType::Any || to == PortType::Any);
		if (to == PortType::Text && from != PortType::Text)
			allowed = true;   // anything is written as text
		if (from == PortType::Files && to == PortType::List)
			allowed = true;   // one path per line
		if (!allowed && why != nullptr)
			*why = (Phrase(from) + (IsPlural(from) ? " are" : " is") + " not " + Phrase(to));
		return allowed;
	}

	const DataPortSpec* NodeSpec::Input(const std::string& name) const
	{
		const auto found = std::find_if(inputs.begin(), inputs.end(), [&](const DataPortSpec& port) { return port.name == name; });
		return (found == inputs.end() ? nullptr : &*found);
	}

	const DataPortSpec* NodeSpec::Output(const std::string& name) const
	{
		const auto found = std::find_if(outputs.begin(), outputs.end(), [&](const DataPortSpec& port) { return port.name == name; });
		return (found == outputs.end() ? nullptr : &*found);
	}

	void NodeSpecRegistry::Register(NodeSpec spec)
	{
		if (const auto old = byType.find(spec.type); old != byType.end())
			typeOfId.erase(old->second.id);
		typeOfId[spec.id] = spec.type;
		const std::string type = spec.type;
		byType[type] = std::move(spec);
	}

	const NodeSpec* NodeSpecRegistry::Find(const std::string& type) const
	{
		if (const auto found = byType.find(type); found != byType.end())
			return &found->second;
		if (const auto byId = typeOfId.find(type); byId != typeOfId.end())
			return &byType.at(byId->second);
		return nullptr;
	}

	std::vector<const NodeSpec*> NodeSpecRegistry::All() const
	{
		std::vector<const NodeSpec*> specs;
		for (const auto& [type, spec] : byType)
			specs.push_back(&spec);
		std::sort(specs.begin(), specs.end(), [](const NodeSpec* left, const NodeSpec* right)
		{
			const std::size_t leftRank = CategoryRank(left->category);
			const std::size_t rightRank = CategoryRank(right->category);
			if (leftRank != rightRank)
				return (leftRank < rightRank);
			if (left->category != right->category)
				return (left->category < right->category);
			return (left->title != right->title ? left->title < right->title : left->type < right->type);
		});
		return specs;
	}

	std::vector<std::string> NodeSpecRegistry::Categories() const
	{
		std::vector<std::string> categories;
		for (const NodeSpec* spec : All())
			if (std::find(categories.begin(), categories.end(), spec->category) == categories.end())
				categories.push_back(spec->category);
		return categories;
	}

	const NodeSpecRegistry& BuiltInNodeSpecs()
	{
		static const NodeSpecRegistry specs = []
		{
			NodeSpecRegistry registry;
			RegisterBuiltInNodeSpecs(registry);
			return registry;
		}();
		return specs;
	}

	std::string WireKey(const DataWire& wire)
	{
		return ("w" + std::to_string(wire.fromNode) + "." + wire.fromPort);
	}
}

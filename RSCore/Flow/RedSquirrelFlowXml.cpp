#include "RedSquirrelFlowXml.h"

#include <cstdio>
#include <fstream>
#include <sstream>

#include "tinyxml2.h"

namespace redsquirrel
{
	namespace
	{
		using tinyxml2::XMLElement;

		void AddText(tinyxml2::XMLDocument& document, XMLElement* parent, const char* name, const std::string& text)
		{
			XMLElement* element = document.NewElement(name);
			element->SetText(text.c_str());
			parent->InsertEndChild(element);
		}

		std::string TextOf(const XMLElement* parent, const char* name)
		{
			const XMLElement* element = parent ? parent->FirstChildElement(name) : nullptr;
			return element && element->GetText() ? element->GetText() : std::string();
		}

		unsigned NumberOf(const std::string& text)
		{
			return static_cast<unsigned>(std::strtoul(text.c_str(), nullptr, 10));
		}

		// "out=1|in=1|node=5"
		bool ParseConnection(const std::string& text, NodeLink& connection)
		{
			unsigned out = 0;
			unsigned in = 0;
			unsigned node = 0;
			if (std::sscanf(text.c_str(), "out=%u|in=%u|node=%u", &out, &in, &node) != 3 || out == 0 || in == 0 || out > 127 || in > 127)
				return false;
			connection = { static_cast<PinId>(out), node, static_cast<PinId>(in) };
			return true;
		}
	}

	std::string FlowToXml(const FlowGraph& flow)
	{
		tinyxml2::XMLDocument document;
		document.InsertEndChild(document.NewDeclaration());
		XMLElement* root = document.NewElement("APACE");
		root->SetAttribute("FileType", "RedSquirrelFlow");
		root->SetAttribute("Version", "1.0");
		document.InsertEndChild(root);
		XMLElement* element = document.NewElement("flow");
		root->InsertEndChild(element);
		AddText(document, element, "name", flow.name);
		AddText(document, element, "description", flow.description);
		XMLElement* nodes = document.NewElement("nodes");
		element->InsertEndChild(nodes);
		for (const auto& node : flow.Nodes())
		{
			XMLElement* item = document.NewElement("item");
			nodes->InsertEndChild(item);
			AddText(document, item, "nodeType", node->Type());
			AddText(document, item, "id", std::to_string(node->id));
			AddText(document, item, "name", node->name);
			AddText(document, item, "maxVisits", std::to_string(node->maxVisits));
			XMLElement* connections = document.NewElement("connections");
			item->InsertEndChild(connections);
			for (const NodeLink& connection : node->connections)
				AddText(document, connections, "item", "out=" + std::to_string(connection.outputPin) + "|in=" +
					std::to_string(connection.inputPin) + "|node=" + std::to_string(connection.target));
			char position[64];
			std::snprintf(position, sizeof(position), "X=%.1f|Y=%.1f", node->position.x, node->position.y);
			AddText(document, item, "nodePosition", position);
			XMLElement* properties = document.NewElement("properties");
			item->InsertEndChild(properties);
			for (const NodeProperty& property : node->properties)
				AddText(document, properties, property.key.c_str(), property.value);
		}
		tinyxml2::XMLPrinter printer;
		document.Print(&printer);
		return printer.CStr();
	}

	bool SaveFlow(const FlowGraph& flow, const std::filesystem::path& file)
	{
		std::error_code error;
		if (file.has_parent_path())
			std::filesystem::create_directories(file.parent_path(), error);
		std::ofstream stream(file, std::ios::binary);
		stream << FlowToXml(flow);
		return static_cast<bool>(stream);
	}

	LoadedFlow FlowFromXml(const FlowRegistry& registry, const std::string& xml)
	{
		LoadedFlow loaded;
		tinyxml2::XMLDocument document;
		if (document.Parse(xml.c_str(), xml.size()) != tinyxml2::XML_SUCCESS)
		{
			loaded.warnings.push_back(std::string("Not readable as XML: ") + document.ErrorStr());
			return loaded;
		}
		const XMLElement* root = document.FirstChildElement("APACE");
		const char* fileType = root ? root->Attribute("FileType") : nullptr;
		const XMLElement* element = root ? root->FirstChildElement("flow") : nullptr;
		if (!fileType || std::string(fileType) != "RedSquirrelFlow" || !element)
		{
			loaded.warnings.push_back("Not a RedSquirrel flow file");
			return loaded;
		}
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = TextOf(element, "name");
		flow->description = TextOf(element, "description");
		const XMLElement* nodes = element->FirstChildElement("nodes");
		for (const XMLElement* item = nodes ? nodes->FirstChildElement("item") : nullptr; item; item = item->NextSiblingElement("item"))
		{
			const std::string type = TextOf(item, "nodeType");
			const NodeId id = NumberOf(TextOf(item, "id"));
			FlowNode* node = nullptr;
			if (id == kStartNodeId || id == kEndNodeId)
				node = flow->Find(id);
			else
			{
				std::unique_ptr<FlowNode> created = registry.Create(type);
				if (!created)
				{
					loaded.warnings.push_back("Unknown node type " + type + " (id " + std::to_string(id) + ") skipped");
					continue;
				}
				created->id = id;
				node = created.get();
				if (!flow->AddLoaded(std::move(created)))
				{
					loaded.warnings.push_back("Node id " + std::to_string(id) + " is missing or used twice; skipped");
					continue;
				}
			}
			node->name = TextOf(item, "name");
			if (const std::string visits = TextOf(item, "maxVisits"); !visits.empty())
				node->maxVisits = static_cast<int>(NumberOf(visits));
			float x = 0.0f;
			float y = 0.0f;
			if (std::sscanf(TextOf(item, "nodePosition").c_str(), "X=%f|Y=%f", &x, &y) == 2)
				node->position = { x, y };
			const XMLElement* properties = item->FirstChildElement("properties");
			for (const XMLElement* property = properties ? properties->FirstChildElement() : nullptr; property; property = property->NextSiblingElement())
			{
				if (NodeProperty* known = node->Property(property->Name()))
					known->value = property->GetText() ? property->GetText() : "";
				else
					loaded.warnings.push_back("Setting " + std::string(property->Name()) + " of \"" + node->name + "\" is no longer known; ignored");
			}
		}
		// Links after all nodes exist, checked like a person drawing them.
		for (const XMLElement* item = nodes ? nodes->FirstChildElement("item") : nullptr; item; item = item->NextSiblingElement("item"))
		{
			const NodeId source = NumberOf(TextOf(item, "id"));
			const XMLElement* connections = item->FirstChildElement("connections");
			for (const XMLElement* link = connections ? connections->FirstChildElement("item") : nullptr; link; link = link->NextSiblingElement("item"))
			{
				NodeLink connection;
				const std::string text = link->GetText() ? link->GetText() : "";
				if (!ParseConnection(text, connection))
				{
					loaded.warnings.push_back("Link \"" + text + "\" of node " + std::to_string(source) + " is not readable");
					continue;
				}
				const std::string refused = flow->Connect(source, connection.outputPin, connection.target, connection.inputPin);
				if (!refused.empty())
					loaded.warnings.push_back("Link " + text + " of node " + std::to_string(source) + " dropped: " + refused);
			}
		}
		loaded.flow = std::move(flow);
		return loaded;
	}

	LoadedFlow LoadFlow(const FlowRegistry& registry, const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
			return { nullptr, { "Cannot open the flow file" } };
		std::ostringstream buffer;
		buffer << stream.rdbuf();
		return FlowFromXml(registry, buffer.str());
	}
}

#include "RedSquirrelFlowXml.h"

#include <cstdlib>
#include <fstream>
#include <map>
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

		// "out=1|in=1|node=5" or "X=10|Y=20" as name -> value.
		std::map<std::string, std::string> Fields(const std::string& text)
		{
			std::map<std::string, std::string> fields;
			std::size_t start = 0;
			while (start < text.size())
			{
				const std::size_t bar = text.find('|', start);
				const std::string field = text.substr(start, bar == std::string::npos ? std::string::npos : bar - start);
				const std::size_t equals = field.find('=');
				if (equals != std::string::npos)
					fields[field.substr(0, equals)] = field.substr(equals + 1);
				if (bar == std::string::npos)
					break;
				start = bar + 1;
			}
			return fields;
		}

		bool WholeNumber(const std::map<std::string, std::string>& fields, const char* name, unsigned& value)
		{
			const auto found = fields.find(name);
			if (found == fields.end() || found->second.empty())
				return false;
			char* end = nullptr;
			value = static_cast<unsigned>(std::strtoul(found->second.c_str(), &end, 10));
			return *end == '\0';
		}

		bool Decimal(const std::map<std::string, std::string>& fields, const char* name, float& value)
		{
			const auto found = fields.find(name);
			if (found == fields.end() || found->second.empty())
				return false;
			char* end = nullptr;
			value = std::strtof(found->second.c_str(), &end);
			return *end == '\0';
		}

		bool ParseConnection(const std::string& text, NodeLink& connection)
		{
			const std::map<std::string, std::string> fields = Fields(text);
			unsigned out = 0;
			unsigned in = 0;
			unsigned node = 0;
			if (!WholeNumber(fields, "out", out) || !WholeNumber(fields, "in", in) || !WholeNumber(fields, "node", node) ||
				out == 0 || in == 0 || out > 127 || in > 127)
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
		if (!flow.section.empty())
			AddText(document, element, "section", flow.section);
		if (!flow.stage.empty())
			AddText(document, element, "stage", flow.stage);
		if (!flow.tags.empty())
		{
			XMLElement* tags = document.NewElement("tags");
			element->InsertEndChild(tags);
			for (const std::string& tag : flow.tags)
				AddText(document, tags, "item", tag);
		}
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
			if (!node->dslStep.empty())
				AddText(document, item, "dsl", node->dslStep);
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
		flow->section = TextOf(element, "section");
		flow->stage = TextOf(element, "stage");
		if (const XMLElement* tags = element->FirstChildElement("tags"))
			for (const XMLElement* tag = tags->FirstChildElement("item"); tag; tag = tag->NextSiblingElement("item"))
				if (tag->GetText())
					flow->tags.push_back(tag->GetText());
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
			node->dslStep = TextOf(item, "dsl");
			if (const std::string visits = TextOf(item, "maxVisits"); !visits.empty())
				node->maxVisits = static_cast<int>(NumberOf(visits));
			float x = 0.0f;
			float y = 0.0f;
			const std::map<std::string, std::string> position = Fields(TextOf(item, "nodePosition"));
			if (Decimal(position, "X", x) && Decimal(position, "Y", y))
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

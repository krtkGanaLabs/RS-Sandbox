#include "RedSquirrelFlowXml.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <tuple>
#include <fstream>
#include <map>
#include <sstream>

#include "RedSquirrelUserData.h"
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
		XMLElement* root = document.NewElement("RedSquirrelFlow");
		root->SetAttribute("schema", 2);
		document.InsertEndChild(root);
		AddText(document, root, "name", flow.name);
		AddText(document, root, "description", flow.description);
		if (!flow.section.empty())
			AddText(document, root, "section", flow.section);
		if (!flow.stage.empty())
			AddText(document, root, "stage", flow.stage);
		if (flow.stepCap > 0)
			AddText(document, root, "stepCap", std::to_string(flow.stepCap));
		if (!flow.tags.empty())
		{
			XMLElement* tags = document.NewElement("tags");
			root->InsertEndChild(tags);
			for (const std::string& tag : flow.tags)
				AddText(document, tags, "tag", tag);
		}
		std::vector<const FlowNode*> ordered;
		for (const auto& node : flow.Nodes())
			ordered.push_back(node.get());
		std::sort(ordered.begin(), ordered.end(), [](const FlowNode* left, const FlowNode* right) { return left->id < right->id; });
		XMLElement* nodes = document.NewElement("nodes");
		root->InsertEndChild(nodes);
		for (const FlowNode* node : ordered)
		{
			XMLElement* item = document.NewElement("node");
			nodes->InsertEndChild(item);
			const NodeSpec* spec = flow.SpecOf(node->id);
			item->SetAttribute("id", node->id);
			item->SetAttribute("type", node->Type().c_str());
			item->SetAttribute("version", spec ? spec->version : 1);
			AddText(document, item, "name", node->name);
			AddText(document, item, "maxVisits", std::to_string(node->maxVisits));
			if (!node->dslStep.empty())
				AddText(document, item, "dsl", node->dslStep);
			std::vector<const NodeProperty*> settings;
			for (const NodeProperty& property : node->properties)
				settings.push_back(&property);
			std::stable_sort(settings.begin(), settings.end(), [](const NodeProperty* left, const NodeProperty* right) { return left->key < right->key; });
			XMLElement* settingsElement = document.NewElement("settings");
			item->InsertEndChild(settingsElement);
			for (const NodeProperty* property : settings)
			{
				XMLElement* setting = document.NewElement("setting");
				setting->SetAttribute("key", property->key.c_str());
				setting->SetText(property->value.c_str());
				settingsElement->InsertEndChild(setting);
			}
			std::vector<NodeLink> links = node->connections;
			std::stable_sort(links.begin(), links.end(), [](const NodeLink& left, const NodeLink& right)
				{ return std::tie(left.outputPin, left.target, left.inputPin) < std::tie(right.outputPin, right.target, right.inputPin); });
			XMLElement* linksElement = document.NewElement("links");
			item->InsertEndChild(linksElement);
			for (const NodeLink& link : links)
			{
				XMLElement* element = document.NewElement("link");
				element->SetAttribute("out", static_cast<int>(link.outputPin));
				element->SetAttribute("in", static_cast<int>(link.inputPin));
				element->SetAttribute("to", link.target);
				linksElement->InsertEndChild(element);
			}
		}
		std::vector<DataWire> wires = flow.Wires();
		std::stable_sort(wires.begin(), wires.end(), [](const DataWire& left, const DataWire& right)
			{ return std::tie(left.fromNode, left.fromPort, left.toNode, left.toPort) < std::tie(right.fromNode, right.fromPort, right.toNode, right.toPort); });
		XMLElement* wiresElement = document.NewElement("wires");
		root->InsertEndChild(wiresElement);
		for (const DataWire& wire : wires)
		{
			XMLElement* element = document.NewElement("wire");
			element->SetAttribute("from", wire.fromNode);
			element->SetAttribute("fromPort", wire.fromPort.c_str());
			element->SetAttribute("to", wire.toNode);
			element->SetAttribute("toPort", wire.toPort.c_str());
			wiresElement->InsertEndChild(element);
		}
		XMLElement* layout = document.NewElement("layout");
		root->InsertEndChild(layout);
		for (const FlowNode* node : ordered)
		{
			XMLElement* element = document.NewElement("node");
			element->SetAttribute("id", node->id);
			char coordinate[32];
			std::snprintf(coordinate, sizeof(coordinate), "%.1f", node->position.x);
			element->SetAttribute("x", coordinate);
			std::snprintf(coordinate, sizeof(coordinate), "%.1f", node->position.y);
			element->SetAttribute("y", coordinate);
			layout->InsertEndChild(element);
		}
		for (const FlowFrame& frame : flow.frames)
		{
			XMLElement* element = document.NewElement("frame");
			element->SetAttribute("title", frame.title.c_str());
			for (const NodeId id : frame.nodes)
			{
				XMLElement* member = document.NewElement("node");
				member->SetAttribute("id", id);
				element->InsertEndChild(member);
			}
			layout->InsertEndChild(element);
		}
		tinyxml2::XMLPrinter printer;
		document.Print(&printer);
		return printer.CStr();
	}

	bool SaveFlow(const FlowGraph& flow, const std::filesystem::path& file)
	{
		std::string problem;
		return WriteFileAtomic(file, FlowToXml(flow), problem, false);   // the old file stays whole when the new one cannot be written
	}

	namespace
	{
		using tinyxml2::XMLElement;

		// The node a file item stands for: Start and End exist already, other types are made. Null (with a warning) when it cannot be.
		FlowNode* NodeForItem(const FlowRegistry& registry, FlowGraph& flow, const std::string& type, NodeId id, LoadedFlow& loaded)
		{
			if (id == kStartNodeId || id == kEndNodeId)
				return flow.Find(id);
			std::unique_ptr<FlowNode> created = registry.Create(type);
			if (!created)
			{
				loaded.warnings.push_back("Unknown node type " + type + " (id " + std::to_string(id) + ") skipped");
				return nullptr;
			}
			created->id = id;
			FlowNode* node = created.get();
			if (!flow.AddLoaded(std::move(created)))
			{
				loaded.warnings.push_back("Node id " + std::to_string(id) + " is missing or used twice; skipped");
				return nullptr;
			}
			return node;
		}

		void SetSetting(FlowNode& node, const std::string& key, const std::string& value, LoadedFlow& loaded)
		{
			if (NodeProperty* known = node.Property(key))
				known->value = value;
			else
				loaded.warnings.push_back("Setting " + key + " of \"" + node.name + "\" is no longer known; ignored");
		}

		void AddLink(FlowGraph& flow, NodeId source, const std::string& text, LoadedFlow& loaded)
		{
			NodeLink connection;
			if (!ParseConnection(text, connection))
			{
				loaded.warnings.push_back("Link \"" + text + "\" of node " + std::to_string(source) + " is not readable");
				return;
			}
			const std::string refused = flow.Connect(source, connection.outputPin, connection.target, connection.inputPin);
			if (!refused.empty())
				loaded.warnings.push_back("Link " + text + " of node " + std::to_string(source) + " dropped: " + refused);
		}

		std::string AttributeText(const XMLElement* element, const char* name)
		{
			const char* text = element->Attribute(name);
			return text ? text : std::string();
		}

		void ReadMeta(FlowGraph& flow, const XMLElement* element, const char* tagName)
		{
			flow.name = TextOf(element, "name");
			flow.description = TextOf(element, "description");
			flow.section = TextOf(element, "section");
			flow.stage = TextOf(element, "stage");
			{
				const std::string cap = TextOf(element, "stepCap");
				flow.stepCap = (cap.empty() || cap.find_first_not_of("0123456789") != std::string::npos || cap.size() > 4) ? 0 : std::atoi(cap.c_str());
			}
			if (const XMLElement* tags = element->FirstChildElement("tags"))
				for (const XMLElement* tag = tags->FirstChildElement(tagName); tag; tag = tag->NextSiblingElement(tagName))
					if (tag->GetText())
						flow.tags.push_back(tag->GetText());
		}

		void ReadSchema1(const FlowRegistry& registry, FlowGraph& flow, const XMLElement* element, LoadedFlow& loaded)
		{
			ReadMeta(flow, element, "item");
			const XMLElement* nodes = element->FirstChildElement("nodes");
			for (const XMLElement* item = nodes ? nodes->FirstChildElement("item") : nullptr; item; item = item->NextSiblingElement("item"))
			{
				FlowNode* node = NodeForItem(registry, flow, TextOf(item, "nodeType"), NumberOf(TextOf(item, "id")), loaded);
				if (!node)
					continue;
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
					SetSetting(*node, property->Name(), property->GetText() ? property->GetText() : "", loaded);
			}
			// Links after all nodes exist, checked like a person drawing them.
			for (const XMLElement* item = nodes ? nodes->FirstChildElement("item") : nullptr; item; item = item->NextSiblingElement("item"))
			{
				const NodeId source = NumberOf(TextOf(item, "id"));
				const XMLElement* connections = item->FirstChildElement("connections");
				for (const XMLElement* link = connections ? connections->FirstChildElement("item") : nullptr; link; link = link->NextSiblingElement("item"))
					AddLink(flow, source, link->GetText() ? link->GetText() : "", loaded);
			}
		}

		void ReadSchema2(const FlowRegistry& registry, FlowGraph& flow, const XMLElement* root, LoadedFlow& loaded)
		{
			ReadMeta(flow, root, "tag");
			const XMLElement* nodes = root->FirstChildElement("nodes");
			for (const XMLElement* item = nodes ? nodes->FirstChildElement("node") : nullptr; item; item = item->NextSiblingElement("node"))
			{
				FlowNode* node = NodeForItem(registry, flow, AttributeText(item, "type"), NumberOf(AttributeText(item, "id")), loaded);
				if (!node)
					continue;
				node->name = TextOf(item, "name");
				node->dslStep = TextOf(item, "dsl");
				if (const std::string visits = TextOf(item, "maxVisits"); !visits.empty())
					node->maxVisits = static_cast<int>(NumberOf(visits));
				const XMLElement* settings = item->FirstChildElement("settings");
				for (const XMLElement* setting = settings ? settings->FirstChildElement("setting") : nullptr; setting; setting = setting->NextSiblingElement("setting"))
					SetSetting(*node, AttributeText(setting, "key"), setting->GetText() ? setting->GetText() : "", loaded);
			}
			// Layout is its own block; a node without an entry stays at 0,0.
			const XMLElement* layout = root->FirstChildElement("layout");
			for (const XMLElement* entry = layout ? layout->FirstChildElement("node") : nullptr; entry; entry = entry->NextSiblingElement("node"))
			{
				FlowNode* node = flow.Find(NumberOf(AttributeText(entry, "id")));
				std::map<std::string, std::string> fields = { { "X", AttributeText(entry, "x") }, { "Y", AttributeText(entry, "y") } };
				float x = 0.0f;
				float y = 0.0f;
				if (node && Decimal(fields, "X", x) && Decimal(fields, "Y", y))
					node->position = { x, y };
			}
			for (const XMLElement* entry = layout ? layout->FirstChildElement("frame") : nullptr; entry; entry = entry->NextSiblingElement("frame"))
			{
				FlowFrame frame;
				frame.title = AttributeText(entry, "title");
				for (const XMLElement* member = entry->FirstChildElement("node"); member; member = member->NextSiblingElement("node"))
					if (flow.Find(NumberOf(AttributeText(member, "id"))) != nullptr)
						frame.nodes.push_back(NumberOf(AttributeText(member, "id")));
				if (!frame.nodes.empty())
					flow.frames.push_back(std::move(frame));
			}
			for (const XMLElement* item = nodes ? nodes->FirstChildElement("node") : nullptr; item; item = item->NextSiblingElement("node"))
			{
				const NodeId source = NumberOf(AttributeText(item, "id"));
				const XMLElement* links = item->FirstChildElement("links");
				for (const XMLElement* link = links ? links->FirstChildElement("link") : nullptr; link; link = link->NextSiblingElement("link"))
					AddLink(flow, source, "out=" + AttributeText(link, "out") + "|in=" + AttributeText(link, "in") + "|node=" + AttributeText(link, "to"), loaded);
			}
			const XMLElement* wires = root->FirstChildElement("wires");
			for (const XMLElement* element = wires ? wires->FirstChildElement("wire") : nullptr; element; element = element->NextSiblingElement("wire"))
			{
				const NodeId from = NumberOf(AttributeText(element, "from"));
				const NodeId to = NumberOf(AttributeText(element, "to"));
				const std::string fromPort = AttributeText(element, "fromPort");
				const std::string toPort = AttributeText(element, "toPort");
				const std::string refused = flow.ConnectData(from, fromPort, to, toPort);
				if (!refused.empty())
					loaded.warnings.push_back("Wire " + std::to_string(from) + "." + fromPort + " -> " + std::to_string(to) + "." + toPort + " dropped: " + refused);
			}
		}

		// The context key a port reads or writes: its setting's value, or the port name when it has no setting.
		std::string KeyOfPort(const FlowNode& node, const DataPortSpec& port)
		{
			return (port.settingKey.empty() ? port.name : node.Text(port.settingKey));
		}

		// Schema 1 to 2: an output key read by a later node's input becomes a wire when it is already a wire key;
		// other keys stay as the settings say, and the note says so.
		void MigrateKeys(FlowGraph& flow, LoadedFlow& loaded)
		{
			for (const auto& source : flow.Nodes())
			{
				const NodeSpec* sourceSpec = flow.SpecOf(source->id);
				if (!sourceSpec)
					continue;
				for (const DataPortSpec& output : sourceSpec->outputs)
				{
					const std::string key = KeyOfPort(*source, output);
					if (key.empty())
						continue;
					for (const auto& target : flow.Nodes())
					{
						const NodeSpec* targetSpec = flow.SpecOf(target->id);
						if (!targetSpec || target->id <= source->id)
							continue;
						for (const DataPortSpec& input : targetSpec->inputs)
						{
							if (KeyOfPort(*target, input) != key)
								continue;
							const DataWire wire = { source->id, output.name, target->id, input.name };
							if (key != WireKey(wire))
							{
								loaded.notes.push_back("kept v1 key '" + key + "' between " + std::to_string(source->id) + " and " + std::to_string(target->id));
								continue;
							}
							const std::string refused = flow.ConnectData(wire.fromNode, wire.fromPort, wire.toNode, wire.toPort);
							if (!refused.empty())
								loaded.notes.push_back("kept v1 key '" + key + "' between " + std::to_string(source->id) + " and " + std::to_string(target->id) + ": " + refused);
						}
					}
				}
			}
		}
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
		const XMLElement* schema2 = document.FirstChildElement("RedSquirrelFlow");
		const XMLElement* root = document.FirstChildElement("APACE");
		const char* fileType = root ? root->Attribute("FileType") : nullptr;
		const XMLElement* element = root ? root->FirstChildElement("flow") : nullptr;
		if (!schema2 && (!fileType || std::string(fileType) != "RedSquirrelFlow" || !element))
		{
			loaded.warnings.push_back("Not a RedSquirrel playbook file");
			return loaded;
		}
		auto flow = std::make_unique<FlowGraph>(registry);
		if (schema2)
		{
			loaded.schema = 2;
			ReadSchema2(registry, *flow, schema2, loaded);
		}
		else
		{
			loaded.schema = 1;
			ReadSchema1(registry, *flow, element, loaded);
			MigrateKeys(*flow, loaded);
		}
		loaded.flow = std::move(flow);
		return loaded;
	}

	LoadedFlow LoadFlow(const FlowRegistry& registry, const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
		{
			LoadedFlow unreadable;
			unreadable.warnings.push_back("Cannot open the playbook file");
			return unreadable;
		}
		std::ostringstream buffer;
		buffer << stream.rdbuf();
		return FlowFromXml(registry, buffer.str());
	}
}

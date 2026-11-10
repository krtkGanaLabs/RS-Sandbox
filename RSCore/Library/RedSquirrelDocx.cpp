#include "RedSquirrelDocx.h"

#include <cctype>
#include <cstring>
#include <map>
#include <tinyxml2.h>

#include "RedSquirrelZip.h"

namespace redsquirrel
{
	namespace
	{
		using tinyxml2::XMLElement;

		std::string Lower(std::string text)
		{
			for (char& letter : text)
				letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			return text;
		}

		bool Named(const XMLElement* element, const char* name)
		{
			return (element != nullptr && std::strcmp(element->Name(), name) == 0);
		}

		const XMLElement* Child(const XMLElement* element, const char* name)
		{
			return element != nullptr ? element->FirstChildElement(name) : nullptr;
		}

		std::string Attribute(const XMLElement* element, const char* name)
		{
			const char* value = element != nullptr ? element->Attribute(name) : nullptr;
			return value != nullptr ? value : "";
		}

		// styleId -> heading level (1-6), from styles.xml: the names there are English whatever the Word language.
		std::map<std::string, int> HeadingStyles(const std::string& stylesXml)
		{
			std::map<std::string, int> levels;
			tinyxml2::XMLDocument styles;
			if (stylesXml.empty() || styles.Parse(stylesXml.c_str(), stylesXml.size()) != tinyxml2::XML_SUCCESS)
				return levels;
			for (const XMLElement* style = Child(styles.RootElement(), "w:style"); style != nullptr; style = style->NextSiblingElement("w:style"))
			{
				const std::string name = Lower(Attribute(Child(style, "w:name"), "w:val"));
				const std::string id = Attribute(style, "w:styleId");
				if (name == "title")
					levels[id] = 1;
				else if (name.rfind("heading ", 0) == 0 && name.size() == 9 && name[8] >= '1' && name[8] <= '6')
					levels[id] = name[8] - '0';
			}
			return levels;
		}

		int HeadingLevel(const std::string& styleId, const std::map<std::string, int>& styles)
		{
			const auto found = styles.find(styleId);
			if (found != styles.end())
				return found->second;
			const std::string lowered = Lower(styleId);   // no styles.xml: Word's English ids
			if (lowered == "title")
				return 1;
			if (lowered.rfind("heading", 0) == 0 && lowered.size() == 8 && lowered[7] >= '1' && lowered[7] <= '6')
				return lowered[7] - '0';
			return 0;
		}

		// The text of runs under an element (a paragraph, a hyperlink, a field), bold marked.
		void Runs(const XMLElement* parent, std::string& text)
		{
			for (const XMLElement* child = parent->FirstChildElement(); child != nullptr; child = child->NextSiblingElement())
			{
				if (Named(child, "w:hyperlink") || Named(child, "w:smartTag") || Named(child, "w:fldSimple") || Named(child, "w:ins"))
				{
					Runs(child, text);
					continue;
				}
				if (!Named(child, "w:r"))
					continue;
				const XMLElement* properties = Child(child, "w:rPr");
				const XMLElement* boldElement = Child(properties, "w:b");
				const bool bold = boldElement != nullptr && Attribute(boldElement, "w:val") != "0" && Attribute(boldElement, "w:val") != "false";
				std::string piece;
				for (const XMLElement* part = child->FirstChildElement(); part != nullptr; part = part->NextSiblingElement())
				{
					if (Named(part, "w:t") && part->GetText() != nullptr)
						piece += part->GetText();
					else if (Named(part, "w:tab"))
						piece += ' ';
					else if (Named(part, "w:br") || Named(part, "w:cr"))
						piece += '\n';
					else if (Named(part, "w:drawing") || Named(part, "w:pict"))
						piece += "[picture]";
				}
				const bool hasWords = piece.find_first_not_of(" \n") != std::string::npos;
				text += bold && hasWords ? "**" + piece + "**" : piece;
			}
		}

		std::string Trim(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\n");
			const std::size_t last = text.find_last_not_of(" \t\n");
			return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
		}

		std::string Paragraph(const XMLElement* paragraph, const std::map<std::string, int>& styles)
		{
			std::string text;
			Runs(paragraph, text);
			text = Trim(text);
			while (text.find("****") != std::string::npos)   // two bold runs next to each other are one bold span
				text.erase(text.find("****"), 4);
			if (text.empty())
				return {};
			const XMLElement* properties = Child(paragraph, "w:pPr");
			const int level = HeadingLevel(Attribute(Child(properties, "w:pStyle"), "w:val"), styles);
			if (level > 0)
			{
				// A heading is plain text; bold marks inside it add nothing.
				std::string plain;
				for (std::size_t at = 0; at < text.size(); ++at)
					if (!(text[at] == '*' && at + 1 < text.size() && text[at + 1] == '*'))
						plain += text[at];
					else
						++at;
				return (std::string(static_cast<std::size_t>(level), '#') + " " + plain);
			}
			if (const XMLElement* numbering = Child(properties, "w:numPr"))
			{
				const int depth = Child(numbering, "w:ilvl") != nullptr ? Child(numbering, "w:ilvl")->IntAttribute("w:val") : 0;
				return (std::string(static_cast<std::size_t>(depth > 0 ? depth * 2 : 0), ' ') + "- " + text);
			}
			return text;
		}

		std::string Cell(const XMLElement* cell, const std::map<std::string, int>& styles)
		{
			std::string text;
			for (const XMLElement* paragraph = Child(cell, "w:p"); paragraph != nullptr; paragraph = paragraph->NextSiblingElement("w:p"))
			{
				const std::string line = Paragraph(paragraph, styles);
				if (!line.empty())
					text += (text.empty() ? "" : " ") + line;
			}
			for (char& letter : text)
				if (letter == '\n' || letter == '|')
					letter = letter == '|' ? '/' : ' ';
			return text;
		}

		std::string Table(const XMLElement* table, const std::map<std::string, int>& styles)
		{
			std::string markdown;
			bool first = true;
			for (const XMLElement* row = Child(table, "w:tr"); row != nullptr; row = row->NextSiblingElement("w:tr"))
			{
				std::string line = "|";
				int cells = 0;
				for (const XMLElement* cell = Child(row, "w:tc"); cell != nullptr; cell = cell->NextSiblingElement("w:tc"))
				{
					line += " " + Cell(cell, styles) + " |";
					++cells;
				}
				markdown += line + "\n";
				if (first)
				{
					markdown += "|";
					for (int index = 0; index < cells; ++index)
						markdown += " --- |";
					markdown += "\n";
					first = false;
				}
			}
			return markdown;
		}
	}

	std::string DocxToMarkdown(const std::string& bytes, std::string& error)
	{
		const ZipReader archive(bytes, error);
		if (!error.empty())
			return {};
		const std::optional<std::string> document = archive.Read("word/document.xml", error);
		if (!document)
			return {};
		std::string ignored;
		const std::map<std::string, int> styles = HeadingStyles(archive.Read("word/styles.xml", ignored).value_or(std::string()));

		tinyxml2::XMLDocument xml;
		if (xml.Parse(document->c_str(), document->size()) != tinyxml2::XML_SUCCESS)
		{
			error = "word/document.xml is not readable XML";
			return {};
		}
		const XMLElement* body = Child(xml.RootElement(), "w:body");
		if (body == nullptr)
		{
			error = "no document body";
			return {};
		}
		std::string markdown;
		bool lastWasListItem = false;
		for (const XMLElement* block = body->FirstChildElement(); block != nullptr; block = block->NextSiblingElement())
		{
			std::string piece;
			bool listItem = false;
			if (Named(block, "w:p"))
			{
				piece = Paragraph(block, styles);
				listItem = piece.find("- ") != std::string::npos && piece.find_first_not_of(' ') == piece.find("- ");
			}
			else if (Named(block, "w:tbl"))
				piece = Table(block, styles);
			else if (Named(block, "w:sdt"))   // a content control (often the table of contents): its paragraphs
			{
				if (const XMLElement* content = Child(block, "w:sdtContent"))
					for (const XMLElement* paragraph = Child(content, "w:p"); paragraph != nullptr; paragraph = paragraph->NextSiblingElement("w:p"))
					{
						const std::string line = Paragraph(paragraph, styles);
						if (!line.empty())
							piece += (piece.empty() ? "" : "\n") + line;
					}
			}
			if (piece.empty())
				continue;
			while (!piece.empty() && piece.back() == '\n')
				piece.pop_back();
			if (!markdown.empty())
				markdown += listItem && lastWasListItem ? "\n" : "\n\n";
			markdown += piece;
			lastWasListItem = listItem;
		}
		return markdown;
	}
}

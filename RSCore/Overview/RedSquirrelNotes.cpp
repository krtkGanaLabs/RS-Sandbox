#include "RedSquirrelNotes.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>

#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(line);
			}
			return lines;
		}

		std::string Trim(std::string text)
		{
			const std::size_t first = text.find_first_not_of(" \t");
			const std::size_t last = text.find_last_not_of(" \t");
			return (first == std::string::npos ? std::string() : text.substr(first, last - first + 1));
		}

		std::string Today()
		{
			const std::time_t now = std::time(nullptr);
			std::tm parts{};
#ifdef _WIN32
			localtime_s(&parts, &now);
#else
			localtime_r(&now, &parts);
#endif
			char text[16];
			std::strftime(text, sizeof(text), "%Y-%m-%d", &parts);
			return text;
		}

		std::string Slug(const std::string& text)
		{
			std::string slug;
			for (const char character : text)
			{
				const unsigned char letter = static_cast<unsigned char>(character);
				if (std::isalnum(letter))
					slug += static_cast<char>(std::tolower(letter));
				else if (!slug.empty() && slug.back() != '-')
					slug += '-';
				if (slug.size() >= 40)
					break;
			}
			while (!slug.empty() && slug.back() == '-')
				slug.pop_back();
			return (slug.empty() ? std::string("note") : slug);
		}

		// The header block between "---" lines on top, as key -> value, and the text after it.
		std::map<std::string, std::string> Header(const std::string& text, std::string& body)
		{
			std::map<std::string, std::string> header;
			body = text;
			if (text.rfind("---", 0) != 0)
				return header;
			const std::size_t end = text.find("\n---", 3);
			if (end == std::string::npos)
				return header;
			for (const std::string& line : Lines(text.substr(3, end - 3)))
				if (const std::size_t colon = line.find(':'); colon != std::string::npos)
					header[Trim(line.substr(0, colon))] = Trim(line.substr(colon + 1));
			const std::size_t after = text.find('\n', end + 4);
			body = after == std::string::npos ? std::string() : text.substr(after + 1);
			const std::size_t start = body.find_first_not_of("\r\n");
			body = start == std::string::npos ? std::string() : body.substr(start);
			return header;
		}

		std::string FirstHeading(const std::string& body)
		{
			for (const std::string& line : Lines(body))
				if (line.rfind("# ", 0) == 0)
					return Trim(line.substr(2));
			return {};
		}

		std::string FirstSentence(const std::string& body)
		{
			bool afterTitle = false;
			for (const std::string& line : Lines(body))
			{
				std::string text = Trim(line);
				if (text.rfind(">", 0) == 0)
				{
					// A quote or callout reads as its words: "> [!NOTE] Study run" is "Study run".
					text = Trim(text.substr(1));
					if (text.rfind("[!", 0) == 0 && text.find(']') != std::string::npos)
						text = Trim(text.substr(text.find(']') + 1));
				}
				if (text.rfind("# ", 0) == 0)
				{
					afterTitle = true;
					continue;
				}
				if (!afterTitle || text.empty() || text[0] == '#' || text[0] == '|' || text.rfind("```", 0) == 0 || text.rfind("---", 0) == 0)
					continue;
				return (text.size() > 160 ? text.substr(0, 157) + "..." : text);
			}
			return {};
		}

		std::string Anchor(const std::string& title)
		{
			return Slug(title);
		}
	}

	NoteStore::NoteStore(std::filesystem::path folder) : folder(std::move(folder))
	{
	}

	std::vector<NoteInfo> NoteStore::List() const
	{
		std::vector<NoteInfo> notes;
		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(folder, error))
		{
			if (!entry.is_regular_file() || entry.path().extension() != ".md")
				continue;
			std::ifstream file(entry.path(), std::ios::binary);
			std::stringstream text;
			text << file.rdbuf();
			std::string body;
			const std::map<std::string, std::string> header = Header(text.str(), body);
			NoteInfo note;
			note.id = entry.path().stem().string();
			note.kind = header.count("kind") ? header.at("kind") : "saved";
			note.title = header.count("title") ? header.at("title") : FirstHeading(body);
			note.date = header.count("date") ? header.at("date") : note.id.substr(0, 10);
			note.firstLine = FirstSentence(body);
			note.bytes = static_cast<std::size_t>(entry.file_size(error));
			notes.push_back(std::move(note));
		}
		std::sort(notes.begin(), notes.end(), [](const NoteInfo& left, const NoteInfo& right) { return left.id > right.id; });
		return notes;
	}

	std::string NoteStore::Save(const std::string& kind, const std::string& markdown, const std::string& title)
	{
		std::string body;
		Header(markdown, body);   // a header the text already had is replaced by ours
		const std::string name = title.empty() ? FirstHeading(body) : title;
		const std::string stamp = Today() + "-" + std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
			std::chrono::system_clock::now().time_since_epoch()).count() % 100000);
		const std::string id = stamp + "-" + Slug(name.empty() ? kind : name);
		const std::string text = "---\nkind: " + kind + "\ntitle: " + (name.empty() ? kind : name) + "\ndate: " + Today() + "\n---\n\n" + body;
		std::string problem;
		// Whole or not at all: a full disk or a locked folder leaves no half note (and says so by returning no id).
		return (WriteFileAtomic(folder / (id + ".md"), text, problem, false) ? id : std::string());
	}

	std::string NoteStore::Read(const std::string& id) const
	{
		if (id.find_first_of("/\\") != std::string::npos || id.find("..") != std::string::npos)
			return {};
		std::ifstream file(folder / (id + ".md"), std::ios::binary);
		std::stringstream text;
		text << file.rdbuf();
		std::string body;
		Header(text.str(), body);
		return body;
	}

	bool NoteStore::Update(const std::string& id, const std::string& markdown)
	{
		if (id.empty() || id.find_first_of("/\\") != std::string::npos || id.find("..") != std::string::npos)
			return false;
		const std::filesystem::path path = folder / (id + ".md");
		std::ifstream existing(path, std::ios::binary);
		if (!existing)
			return false;
		std::stringstream text;
		text << existing.rdbuf();
		existing.close();
		std::string oldBody;
		std::map<std::string, std::string> header = Header(text.str(), oldBody);
		std::string body;
		Header(markdown, body);   // a header pasted into the text is not kept twice
		const std::string heading = FirstHeading(body);
		const std::string kind = header.count("kind") ? header.at("kind") : "saved";
		const std::string title = !heading.empty() ? heading : header.count("title") ? header.at("title") : kind;
		const std::string result = "---\nkind: " + kind + "\ntitle: " + title + "\ndate: " + (header.count("date") ? header.at("date") : Today()) + "\n---\n\n" + body;
		std::string problem;
		return WriteFileAtomic(path, result, problem, false);   // the old note stays whole when the new text cannot be written
	}

	bool NoteStore::Remove(const std::string& id)
	{
		if (id.empty() || id.find_first_of("/\\") != std::string::npos || id.find("..") != std::string::npos)
			return false;
		std::error_code error;
		return std::filesystem::remove(folder / (id + ".md"), error);
	}

	std::string CleanImported(const std::string& answer)
	{
		std::string text;
		text.reserve(answer.size());
		for (const char character : answer)
		{
			const unsigned char byte = static_cast<unsigned char>(character);
			if ((byte >= 0x20 && byte != 0x7F) || character == '\n' || character == '\t')
				text += character;   // bytes of 0x80 and up are kept: they carry UTF-8
		}
		// One fenced block around everything: take the fence off.
		const std::string trimmed = Trim(text);
		if (trimmed.rfind("```", 0) == 0 && trimmed.size() > 6 && trimmed.compare(trimmed.size() - 3, 3, "```") == 0)
		{
			const std::size_t firstLineEnd = trimmed.find('\n');
			if (firstLineEnd != std::string::npos)
				text = trimmed.substr(firstLineEnd + 1, trimmed.size() - 3 - firstLineEnd - 1);
		}
		std::string body;
		const auto header = Header(text, body);
		if (!header.empty())
			return body;
		// Talk before the first heading ("Here is the page:") is not part of the page.
		const std::size_t heading = text.find("\n# ");
		if (text.rfind("# ", 0) != 0 && heading != std::string::npos)
		{
			// A fence opened in the talk before the page closes at its end: that closing line goes too.
			const bool fenced = text.substr(0, heading).find("```") != std::string::npos;
			text = text.substr(heading + 1);
			if (fenced)
			{
				const std::size_t close = text.rfind("```");
				if (close != std::string::npos && text.find_first_not_of(" \r\n", close + 3) == std::string::npos)
					text = text.substr(0, close);
			}
		}
		return text;
	}

	std::string AtlasPageToMarkdown(const AtlasPage& page)
	{
		const auto link = [](const AtlasRow& row) {
			if (row.kind == "note")
				return row.label;
			if (!row.relPath.empty())
				return ("[" + row.label + "](" + row.relPath + (row.line > 0 ? "#L" + std::to_string(row.line) : std::string()) + ")");
			return ("`" + row.label + "`");
		};
		std::string text = "# " + (page.title.empty() ? page.name : page.title) + "\n\n";
		if (!page.subtitle.empty())
			text += "*" + page.subtitle + "*\n\n";
		if (!page.location.empty())
		{
			for (std::size_t index = 0; index < page.location.size(); ++index)
				text += (index > 0 ? " › " : "") + page.location[index].label;
			text += "\n\n";
		}
		for (const std::string& sentence : page.sentences)
			text += sentence + "\n\n";
		for (const AtlasBanner& banner : page.banners)
			text += "> **" + banner.label + ":** " + banner.text + "\n\n";
		if (!page.layers.empty())
		{
			text += "## How the parts depend on each other\n\n```mermaid\nflowchart TD\n";
			std::map<std::string, std::string> ids;
			const auto id = [&](const std::string& name) {
				auto [entry, added] = ids.emplace(name, "m" + std::to_string(ids.size()));
				(void)added;
				return entry->second;
			};
			for (std::size_t row = 0; row < page.layers.size(); ++row)
			{
				text += "  subgraph " + id("layer:" + page.layers[row].label) + "[\"" + page.layers[row].label + "\"]\n";
				for (const std::string& module : page.layers[row].modules)
					text += "    " + id(module) + "[\"" + module + "\"]\n";
				text += "  end\n";
			}
			for (std::size_t row = 0; row + 1 < page.layers.size(); ++row)
				text += "  " + id("layer:" + page.layers[row].label) + " --> " + id("layer:" + page.layers[row + 1].label) + "\n";
			text += "```\n\n";
			if (!page.layersNote.empty())
				text += page.layersNote + "\n\n";
		}
		if (!page.family.empty())
		{
			text += "## Family\n\n";
			for (const AtlasFamilyEntry& entry : page.family)
				text += std::string(static_cast<std::size_t>((std::max)(0, entry.depth + 2)) * 2, ' ') + "- `" + entry.name + "`\n";
			text += "\n";
		}
		if (!page.grid.columns.empty())
		{
			text += "| ";
			for (const std::string& column : page.grid.columns)
				text += column + " | ";
			text += "\n|";
			for (std::size_t index = 0; index < page.grid.columns.size(); ++index)
				text += "---|";
			text += "\n";
			for (const auto& row : page.grid.rows)
			{
				text += "| ";
				for (const std::string& cell : row)
					text += cell + " | ";
				text += "\n";
			}
			text += "\n";
		}
		for (const AtlasSection& section : page.sections)
		{
			text += "## " + section.title + "\n\n";
			if (!section.note.empty())
				text += section.note + "\n\n";
			for (const AtlasRow& row : section.rows)
				text += "- " + link(row) + (row.detail.empty() ? "" : " · " + row.detail) + "\n";
			if (section.hidden > 0)
				text += "- and " + std::to_string(section.hidden) + " more" + (section.hiddenNote.empty() ? "" : " " + section.hiddenNote) + "\n";
			text += "\n";
		}
		if (!page.code.empty())
		{
			text += "```cpp\n";
			for (const std::string& line : page.code)
				text += line + "\n";
			text += "```\n";
		}
		return text;
	}

	std::string BundleMarkdown(const std::string& title, const std::vector<BundlePage>& pages)
	{
		std::string text = "# " + title + "\n\n## Contents\n\n";
		for (const BundlePage& page : pages)
			text += "- [" + page.title + "](#" + Anchor(page.title) + ")\n";
		text += "\n";
		for (const BundlePage& page : pages)
		{
			text += "<!-- rs-page: " + page.title + " -->\n<a id=\"" + Anchor(page.title) + "\"></a>\n\n";
			// The page's own headings move one level down, so its title is a chapter of the bundle.
			for (const std::string& line : Lines(page.markdown))
				text += (line.rfind("#", 0) == 0 ? "#" + line : line) + "\n";
			text += "\n";
		}
		return text;
	}

	std::vector<BundlePage> SplitBundle(const std::string& bundle)
	{
		std::vector<BundlePage> pages;
		const std::string marker = "<!-- rs-page: ";
		std::size_t at = bundle.find(marker);
		while (at != std::string::npos)
		{
			const std::size_t titleEnd = bundle.find(" -->", at);
			if (titleEnd == std::string::npos)
				break;
			BundlePage page;
			page.title = bundle.substr(at + marker.size(), titleEnd - at - marker.size());
			const std::size_t next = bundle.find(marker, titleEnd);
			const std::string part = bundle.substr(titleEnd + 4, (next == std::string::npos ? bundle.size() : next) - titleEnd - 4);
			for (const std::string& line : Lines(part))
			{
				if (line.rfind("<a id=", 0) == 0)
					continue;
				page.markdown += (line.rfind("##", 0) == 0 ? line.substr(1) : line) + "\n";
			}
			const std::size_t start = page.markdown.find_first_not_of('\n');
			page.markdown = start == std::string::npos ? std::string() : page.markdown.substr(start);
			while (page.markdown.size() > 1 && page.markdown[page.markdown.size() - 1] == '\n' && page.markdown[page.markdown.size() - 2] == '\n')
				page.markdown.pop_back();
			pages.push_back(std::move(page));
			at = next;
		}
		return pages;
	}

	std::size_t TokensFor(std::size_t bytes)
	{
		return ((bytes + 3) / 4);
	}

	std::string SizeLabel(std::size_t bytes)
	{
		const double padded = static_cast<double>(bytes) * 1.1 + 512.0;
		if (padded < 1024.0 * 1024.0)
			return ("≈ " + std::to_string(static_cast<long long>(padded / 1024.0 + 0.999)) + "K");
		const double megabytes = padded / (1024.0 * 1024.0);
		const long long tenths = static_cast<long long>(megabytes * 10.0 + 0.999);
		return ("≈ " + std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + "M");
	}

	GraphFigure MermaidFigure(const std::string& source, std::string& error)
	{
		GraphFigure figure;
		std::vector<std::string> lines = Lines(source);
		std::size_t first = 0;
		while (first < lines.size() && Trim(lines[first]).empty())
			++first;
		if (first == lines.size())
		{
			error = "empty diagram";
			return figure;
		}
		const std::string kind = Trim(lines[first]);
		// Drawn left to right whatever the source says: the canvas runs its lines from a box's right side to the
		// next box's left side, so top-to-bottom charts would bend every line.
		const bool sideways = true;
		if (kind.rfind("flowchart", 0) != 0 && kind.rfind("graph", 0) != 0)
		{
			error = "only flowcharts are drawn here";
			return figure;
		}

		// A node: id, optionally followed by [text], (text), {text}, ((text)), ([text]) or [[text]].
		static const std::regex node(R"(^\s*([A-Za-z0-9_:.\-]+)\s*(\(\(([^)]*)\)\)|\(\[([^\]]*)\]\)|\[\[([^\]]*)\]\]|\[([^\]]*)\]|\(([^)]*)\)|\{([^}]*)\})?(:::[A-Za-z0-9_]+)?)");
		static const std::regex arrow(R"(^\s*(-->|---|-\.->|==>|-\.-|--o|--x)\s*(\|([^|]*)\|)?)");
		const auto clean = [](std::string text) {
			text = Trim(text);
			if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
				text = text.substr(1, text.size() - 2);
			return text;
		};
		const auto readNode = [&](const std::string& text, std::size_t& at) -> std::string {
			std::smatch match;
			const std::string rest = text.substr(at);
			if (!std::regex_search(rest, match, node) || match.position(0) != 0)
				return {};
			const std::string id = match[1].str();
			std::string label;
			for (int group = 3; group <= 8; ++group)
				if (match[group].matched)
					label = clean(match[group].str());
			const auto known = figure.IndexOf(id);
			if (!known)
				figure.nodes.push_back({ id, label.empty() ? id : label, "module", "", 1.0f, 0.0f, 0.0f, true });
			else if (!label.empty())
				figure.nodes[*known].label = label;
			if (match[9].matched && match[9].str() == ":::changed")
				figure.nodes[*figure.IndexOf(id)].kind = "focus";
			at += static_cast<std::size_t>(match.length(0));
			return id;
		};

		for (std::size_t index = first + 1; index < lines.size(); ++index)
		{
			std::string line = Trim(lines[index]);
			if (const std::size_t comment = line.find("%%"); comment != std::string::npos)
				line = Trim(line.substr(0, comment));
			if (!line.empty() && line.back() == ';')
				line.pop_back();
			if (line.empty() || line.rfind("classDef", 0) == 0 || line.rfind("class ", 0) == 0 || line.rfind("style", 0) == 0 ||
				line.rfind("linkStyle", 0) == 0 || line == "end" || line.rfind("direction", 0) == 0)
				continue;
			if (line.rfind("subgraph", 0) == 0)
				continue;   // the boxes inside still draw; the frame around them does not
			std::size_t at = 0;
			std::string from = readNode(line, at);
			if (from.empty())
			{
				error = "line " + std::to_string(index + 1) + " is not understood: " + line;
				return {};
			}
			while (at < line.size())
			{
				std::smatch match;
				const std::string rest = line.substr(at);
				if (!std::regex_search(rest, match, arrow) || match.position(0) != 0)
				{
					error = "line " + std::to_string(index + 1) + " is not understood: " + line;
					return {};
				}
				const bool dashed = match[1].str().find('.') != std::string::npos;
				const std::string label = match[3].matched ? clean(match[3].str()) : std::string();
				at += static_cast<std::size_t>(match.length(0));
				const std::string to = readNode(line, at);
				if (to.empty())
				{
					error = "line " + std::to_string(index + 1) + " has an arrow to nothing";
					return {};
				}
				figure.edges.push_back({ *figure.IndexOf(from), *figure.IndexOf(to), 1.0f, dashed, label });
				from = to;
			}
		}
		if (figure.nodes.empty())
		{
			error = "no boxes";
			return figure;
		}

		// Layers by the longest path from a box nothing points to; boxes in a loop stay where they first were.
		// Edges that close a loop (back to a box on the current path) do not push layers.
		std::vector<bool> backEdge(figure.edges.size(), false);
		{
			std::vector<int> state(figure.nodes.size(), 0);   // 0 new, 1 on the path, 2 done
			std::vector<std::pair<std::size_t, std::size_t>> stack;   // node, next edge to look at
			for (std::size_t start = 0; start < figure.nodes.size(); ++start)
			{
				if (state[start] != 0)
					continue;
				stack.push_back({ start, 0 });
				state[start] = 1;
				while (!stack.empty())
				{
					auto& [current, next] = stack.back();
					if (next >= figure.edges.size())
					{
						state[current] = 2;
						stack.pop_back();
						continue;
					}
					const std::size_t edgeIndex = next++;
					const FigureEdge& edge = figure.edges[edgeIndex];
					if (edge.from != current)
						continue;
					if (state[edge.to] == 1)
						backEdge[edgeIndex] = true;
					else if (state[edge.to] == 0)
					{
						state[edge.to] = 1;
						stack.push_back({ edge.to, 0 });
					}
				}
			}
		}
		std::vector<int> layer(figure.nodes.size(), 0);
		for (std::size_t round = 0; round < figure.nodes.size(); ++round)
		{
			bool moved = false;
			for (std::size_t edgeIndex = 0; edgeIndex < figure.edges.size(); ++edgeIndex)
			{
				const FigureEdge& edge = figure.edges[edgeIndex];
				if (!backEdge[edgeIndex] && edge.from != edge.to && layer[edge.to] < layer[edge.from] + 1)
				{
					layer[edge.to] = layer[edge.from] + 1;
					moved = true;
				}
			}
			if (!moved)
				break;
		}
		std::map<int, int> filled;
		for (std::size_t index = 0; index < figure.nodes.size(); ++index)
		{
			const int place = filled[layer[index]]++;
			const float along = static_cast<float>(layer[index]) * (sideways ? 230.0f : 90.0f);
			const float across = static_cast<float>(place) * (sideways ? 62.0f : 260.0f);
			figure.nodes[index].x = sideways ? along : across;
			figure.nodes[index].y = sideways ? across : along;
		}
		// Each layer centred on the widest one.
		int widest = 0;
		for (const auto& [row, count] : filled)
			widest = (std::max)(widest, count);
		for (std::size_t index = 0; index < figure.nodes.size(); ++index)
		{
			const float shift = static_cast<float>(widest - filled[layer[index]]) * 0.5f * (sideways ? 62.0f : 260.0f);
			(sideways ? figure.nodes[index].y : figure.nodes[index].x) += shift;
		}
		return figure;
	}

	std::string PathsFromRoot(const std::string& markdown, const std::filesystem::path& documentFolder, const std::filesystem::path& root)
	{
		static const std::regex reference(R"(\[([^\]]*)\]\(([^)\s]+)\))");
		std::string result;
		std::size_t copied = 0;
		for (auto match = std::sregex_iterator(markdown.begin(), markdown.end(), reference); match != std::sregex_iterator(); ++match)
		{
			const std::string address = (*match)[2].str();
			const std::size_t anchorAt = address.find('#');
			const std::string pathPart = address.substr(0, anchorAt);
			const bool elsewhere = address.find("://") != std::string::npos || address.rfind("mailto:", 0) == 0 || address.rfind("data:", 0) == 0;
			if (elsewhere || pathPart.empty() || pathPart[0] == '/' || std::filesystem::path(pathPart).is_absolute())
				continue;
			const std::filesystem::path full = (documentFolder / std::filesystem::path(pathPart)).lexically_normal();
			const std::filesystem::path fromRoot = full.lexically_relative(root.lexically_normal());
			const bool inside = !fromRoot.empty() && fromRoot.begin()->string() != "..";
			const std::size_t at = static_cast<std::size_t>(match->position(2));
			result += markdown.substr(copied, at - copied) + (inside ? fromRoot.generic_string() : full.generic_string())
				+ (anchorAt == std::string::npos ? std::string() : address.substr(anchorAt));
			copied = at + address.size();
		}
		result += markdown.substr(copied);
		return result;
	}
}

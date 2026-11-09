#include "RedSquirrelHtmlPage.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace redsquirrel
{
	namespace
	{
		const std::set<std::string> kTags = { "div", "section", "p", "h2", "h3", "h4", "ul", "ol", "li", "table", "thead", "tbody", "tr", "th",
			"td", "b", "strong", "i", "em", "code", "pre", "span", "br", "hr", "blockquote", "small", "mark" };
		const std::set<std::string> kEmpty = { "br", "hr", "rs-img" };
		// Taken out with everything inside them.
		const std::set<std::string> kDropped = { "script", "style", "iframe", "object", "embed", "head", "title", "template", "form", "svg", "math",
			"noscript", "textarea", "select", "button" };
		const std::set<std::string> kClasses = { "grid", "card", "wide", "half", "small", "muted", "accent", "ok", "warn", "bad", "pill" };
		const std::set<std::string> kStyles = { "color", "background", "background-color", "font-weight", "font-style", "border", "border-left",
			"border-radius", "padding", "margin", "text-align", "width" };

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return text;
		}

		std::string Trim(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			const std::size_t last = text.find_last_not_of(" \t\r\n");
			return (first == std::string::npos ? std::string() : text.substr(first, last - first + 1));
		}

		// Escapes for an attribute; an entity already written (&amp;, &#39;) stays as it is, so it is not escaped twice.
		std::string Escape(const std::string& text)
		{
			std::string escaped;
			for (std::size_t at = 0; at < text.size(); ++at)
			{
				const char character = text[at];
				const std::size_t semicolon = character == '&' ? text.find(';', at) : std::string::npos;
				const bool entity = semicolon != std::string::npos && semicolon - at <= 8 && semicolon > at + 1
					&& std::all_of(text.begin() + static_cast<std::ptrdiff_t>(at) + 1, text.begin() + static_cast<std::ptrdiff_t>(semicolon),
						[](char letter) { return std::isalnum(static_cast<unsigned char>(letter)) || letter == '#'; });
				escaped += character == '<' ? "&lt;" : character == '>' ? "&gt;" : character == '"' ? "&quot;" : character == '&' && !entity ? "&amp;"
					: std::string(1, character);
			}
			return escaped;
		}

		// name="value", name='value', name=value and bare names, in order.
		std::vector<std::pair<std::string, std::string>> Attributes(const std::string& text)
		{
			std::vector<std::pair<std::string, std::string>> attributes;
			std::size_t at = 0;
			while (at < text.size())
			{
				while (at < text.size() && (std::isspace(static_cast<unsigned char>(text[at])) || text[at] == '/'))
					++at;
				const std::size_t nameStart = at;
				while (at < text.size() && !std::isspace(static_cast<unsigned char>(text[at])) && text[at] != '=' && text[at] != '/')
					++at;
				if (at == nameStart)
					break;
				const std::string name = Lower(text.substr(nameStart, at - nameStart));
				std::string value;
				while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
					++at;
				if (at < text.size() && text[at] == '=')
				{
					++at;
					while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
						++at;
					if (at < text.size() && (text[at] == '"' || text[at] == '\''))
					{
						const char quote = text[at];
						const std::size_t close = text.find(quote, at + 1);
						value = text.substr(at + 1, (close == std::string::npos ? text.size() : close) - at - 1);
						at = close == std::string::npos ? text.size() : close + 1;
					}
					else
					{
						const std::size_t valueStart = at;
						while (at < text.size() && !std::isspace(static_cast<unsigned char>(text[at])))
							++at;
						value = text.substr(valueStart, at - valueStart);
					}
				}
				attributes.emplace_back(name, value);
			}
			return attributes;
		}

		// Only the allowed classes and style properties; a value that reaches outside (url, expression) loses its property.
		std::string CleanClass(const std::string& value, std::set<std::string>& removed)
		{
			std::string kept;
			std::size_t at = 0;
			while (at < value.size())
			{
				const std::size_t end = value.find(' ', at);
				const std::string name = value.substr(at, end == std::string::npos ? std::string::npos : end - at);
				if (kClasses.count(name) != 0)
					kept += (kept.empty() ? "" : " ") + name;
				else if (!name.empty())
					removed.insert("class " + name);
				at = end == std::string::npos ? value.size() : end + 1;
			}
			return kept;
		}

		std::string CleanStyle(const std::string& value, std::set<std::string>& removed)
		{
			std::string kept;
			std::size_t at = 0;
			while (at < value.size())
			{
				const std::size_t end = value.find(';', at);
				const std::string declaration = value.substr(at, end == std::string::npos ? std::string::npos : end - at);
				at = end == std::string::npos ? value.size() : end + 1;
				const std::size_t colon = declaration.find(':');
				if (colon == std::string::npos)
					continue;
				const std::string property = Lower(Trim(declaration.substr(0, colon)));
				const std::string propertyValue = Trim(declaration.substr(colon + 1));
				const std::string lowerValue = Lower(propertyValue);
				const bool reaches = lowerValue.find("url(") != std::string::npos || lowerValue.find("expression") != std::string::npos
					|| lowerValue.find("javascript") != std::string::npos || lowerValue.find('\\') != std::string::npos;
				if (kStyles.count(property) == 0 || reaches || (property == "width" && propertyValue.find('%') == std::string::npos))
				{
					removed.insert("style " + property + (reaches ? " (reaches outside)" : ""));
					continue;
				}
				kept += property + ": " + propertyValue + "; ";
			}
			return Trim(kept);
		}

		// A repository path with no way out: no scheme, no drive, no leading slash, no "..".
		bool InsideRepository(const std::string& path)
		{
			return (!path.empty() && path.find(':') == std::string::npos && path[0] != '/' && path[0] != '\\' && path.find("..") == std::string::npos);
		}
	}

	std::string HtmlSchemaText()
	{
		return "rs-html v1. A page is a fragment (no html, head or body). Tags: div, section, p, h2, h3, h4, ul, ol, li, table, thead, tbody, "
			"tr, th, td, b, strong, i, em, code, pre, span, br, hr, blockquote, small, mark. Attributes: class (grid, card, wide, half, small, "
			"muted, accent, ok, warn, bad, pill) and style (color, background, font-weight, font-style, border, border-left, border-radius, "
			"padding, margin, text-align, width in %; no url). RedSquirrel elements: <rs-card size=\"wide|half|small\" title=\"...\">, "
			"<rs-link page=\"overview:|file:path|note:id|team:id\">, <rs-code name=\"Qualified::Name\">, <rs-img src=\"repo/relative.png\" alt=\"...\">. "
			"Anything else is removed: script, style and link tags, on* attributes, addresses outside, iframes, forms.";
	}

	CleanedHtml CleanHtml(const std::string& html)
	{
		CleanedHtml result;
		std::set<std::string> removed;
		std::vector<std::string> open;   // the output tags open now, to close what the page left open
		std::size_t at = 0;
		while (at < html.size())
		{
			const std::size_t tagStart = html.find('<', at);
			result.html += html.substr(at, (tagStart == std::string::npos ? html.size() : tagStart) - at);
			if (tagStart == std::string::npos)
				break;
			if (html.compare(tagStart, 4, "<!--") == 0)   // comments go
			{
				const std::size_t close = html.find("-->", tagStart + 4);
				at = close == std::string::npos ? html.size() : close + 3;
				continue;
			}
			const std::size_t tagEnd = html.find('>', tagStart);
			const bool closing = tagStart + 1 < html.size() && html[tagStart + 1] == '/';
			const std::size_t nameStart = tagStart + (closing ? 2 : 1);
			std::size_t nameEnd = nameStart;
			while (nameEnd < html.size() && (std::isalnum(static_cast<unsigned char>(html[nameEnd])) || html[nameEnd] == '-'))
				++nameEnd;
			if (tagEnd == std::string::npos || nameEnd == nameStart)
			{
				result.html += "&lt;";   // a lone '<' is text
				at = tagStart + 1;
				continue;
			}
			const std::string name = Lower(html.substr(nameStart, nameEnd - nameStart));
			const std::string attributeText = html.substr(nameEnd, tagEnd - nameEnd);
			at = tagEnd + 1;
			if (kDropped.count(name) != 0)
			{
				removed.insert(name);
				if (!closing && attributeText.find('/') == std::string::npos)
				{
					const std::string closeTag = "</" + name;
					std::size_t close = Lower(html).find(closeTag, at);
					close = close == std::string::npos ? html.size() : html.find('>', close);
					at = close == std::string::npos ? html.size() : close + 1;
				}
				continue;
			}
			const bool ours = name.rfind("rs-", 0) == 0;
			if (!ours && kTags.count(name) == 0)
			{
				if (name != "html" && name != "body" && name != "!doctype")
					removed.insert(name);
				continue;   // the tag goes, its text stays
			}
			if (closing)
			{
				const std::string outputTag = name == "rs-card" ? "div" : name == "rs-link" || name == "rs-code" ? "a" : name;
				const auto found = std::find(open.rbegin(), open.rend(), name);
				if (found == open.rend())
					continue;
				// Close what was left open inside it, then it.
				while (!open.empty())
				{
					const std::string last = open.back();
					open.pop_back();
					const std::string lastTag = last == "rs-card" ? "div" : last == "rs-link" ? "a" : last == "rs-code" ? "code></a" : last;
					result.html += "</" + lastTag + ">";
					if (last == name)
						break;
				}
				(void)outputTag;
				continue;
			}
			std::string kept;
			std::string classes;
			std::string style;
			std::string title;
			for (const auto& [attribute, value] : Attributes(attributeText))
			{
				if (attribute == "class")
					classes = CleanClass(value, removed);
				else if (attribute == "style")
					style = CleanStyle(value, removed);
				else if (ours && (attribute == "size" || attribute == "title" || attribute == "page" || attribute == "name" || attribute == "src" || attribute == "alt"))
					continue;   // read below
				else
					removed.insert("attribute " + attribute);
			}
			const auto value = [&](const char* key)
			{
				for (const auto& [attribute, attributeValue] : Attributes(attributeText))
					if (attribute == key)
						return attributeValue;
				return std::string();
			};
			if (name == "rs-card")
			{
				const std::string size = value("size") == "wide" || value("size") == "small" ? value("size") : std::string("half");
				classes = "card " + size + (classes.empty() ? "" : " " + classes);
				title = value("title");
				result.html += "<div class=\"" + classes + "\"" + (style.empty() ? "" : " style=\"" + Escape(style) + "\"") + ">";
				if (!title.empty())
					result.html += "<h3>" + Escape(title) + "</h3>";
				open.push_back(name);
				continue;
			}
			if (name == "rs-link" || name == "rs-code")
			{
				const std::string target = name == "rs-link" ? value("page") : value("name");
				const bool known = name == "rs-code" || target.rfind("overview:", 0) == 0 || target.rfind("file:", 0) == 0 || target.rfind("note:", 0) == 0
					|| target.rfind("team:", 0) == 0 || target.rfind("module:", 0) == 0;
				if (target.empty() || !known || target.find_first_of("<>\"") != std::string::npos)
				{
					removed.insert(name + " without a page it can open");
					continue;
				}
				result.html += "<a href=\"rs:" + std::string(name == "rs-link" ? "page:" : "code:") + Escape(target) + "\">" + (name == "rs-code" ? "<code>" : "");
				open.push_back(name);
				continue;
			}
			if (name == "rs-img")
			{
				const std::string source = value("src");
				if (!InsideRepository(source))
				{
					removed.insert("rs-img outside the repository");
					continue;
				}
				result.html += "<img src=\"" + Escape(source) + "\" alt=\"" + Escape(value("alt")) + "\">";
				continue;
			}
			if (ours)
			{
				removed.insert(name);
				continue;
			}
			result.html += "<" + name + (classes.empty() ? "" : " class=\"" + classes + "\"") + (style.empty() ? "" : " style=\"" + Escape(style) + "\"") + ">";
			if (kEmpty.count(name) == 0)
				open.push_back(name);
		}
		while (!open.empty())
		{
			const std::string last = open.back();
			open.pop_back();
			result.html += "</" + std::string(last == "rs-card" ? "div" : last == "rs-link" ? "a" : last == "rs-code" ? "code></a" : last) + ">";
		}
		result.removed.assign(removed.begin(), removed.end());
		return result;
	}

	bool LooksLikeHtml(const std::string& text)
	{
		const std::size_t first = text.find_first_not_of(" \t\r\n");
		if (first == std::string::npos || text[first] != '<')
			return false;
		const std::string start = Lower(text.substr(first, 12));
		return (start.rfind("<!doctype", 0) == 0 || start.rfind("<rs-", 0) == 0 || start.rfind("<div", 0) == 0 || start.rfind("<section", 0) == 0
			|| start.rfind("<h", 0) == 0 || start.rfind("<p", 0) == 0 || start.rfind("<table", 0) == 0 || start.rfind("<html", 0) == 0);
	}
}

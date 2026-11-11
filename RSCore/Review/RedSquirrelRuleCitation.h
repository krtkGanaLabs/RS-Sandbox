#pragma once

#include <string>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// Where a rule or a guideline comes from in the team's own documents ("source" in a rules file), so a finding can
	// say "Style guide §3.2" and link to the page.
	struct RuleCitation
	{
		std::string doc;       // "Style guide"
		std::string section;   // "3.2"
		std::string url;       // optional: a link to the page or the heading

		bool Empty() const { return (doc.empty() && section.empty() && url.empty()); }

		// "Style guide §3.2", "Style guide" or "§3.2"; empty when there is nothing to cite.
		std::string Label() const
		{
			if (doc.empty())
				return (section.empty() ? std::string() : "\xC2\xA7" + section);
			return (section.empty() ? doc : doc + " \xC2\xA7" + section);
		}

		// {doc, section, url}; url only when there is one.
		nlohmann::json ToJson() const
		{
			nlohmann::json object = { { "doc", doc }, { "section", section } };
			if (!url.empty())
				object["url"] = url;
			return object;
		}

		// An object {doc, section, url}, or a plain string taken as the doc; anything else leaves it empty.
		static RuleCitation FromJson(const nlohmann::json& value)
		{
			RuleCitation citation;
			if (value.is_string())
				citation.doc = value.get<std::string>();
			else if (value.is_object())
			{
				citation.doc = value.contains("doc") && value["doc"].is_string() ? value["doc"].get<std::string>() : std::string();
				citation.section = value.contains("section") && value["section"].is_string() ? value["section"].get<std::string>() : std::string();
				citation.url = value.contains("url") && value["url"].is_string() ? value["url"].get<std::string>() : std::string();
			}
			return citation;
		}
	};
}

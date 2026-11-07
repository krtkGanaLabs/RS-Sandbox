#include "RedSquirrelReport.h"

#include "RedSquirrelIds.h"

namespace redsquirrel
{
	namespace
	{
		// Front matter values stay on one line and inside quotes.
		std::string Quoted(std::string_view text)
		{
			std::string quoted = "\"";
			for (const char character : text)
			{
				if (character == '"' || character == '\\')
					quoted += '\\';
				quoted += character == '\n' || character == '\r' ? ' ' : character;
			}
			return (quoted + "\"");
		}

		// Image alt text cannot hold brackets or line breaks.
		std::string AltText(std::string_view text)
		{
			std::string alt;
			for (const char character : text)
				alt += character == '[' || character == ']' || character == '\n' || character == '\r' ? ' ' : character;
			return alt;
		}
	}

	std::string ReportToMarkdown(const Report& report, const SvgColors& colors)
	{
		const std::string createdAt = report.createdAt.empty() ? NowUtc() : report.createdAt;
		std::string markdown = "---\ntitle: " + Quoted(report.title) + "\nrepository: " + Quoted(report.repository) +
			"\nauthor: " + Quoted(report.author) + "\ncreated: " + createdAt + "\ngenerator: RedSquirrel\nformat: rsreport/1\n---\n\n# " + report.title + "\n";
		Json data = { { "format", "rsreport/1" }, { "title", report.title }, { "created", createdAt }, { "sections", Json::array() } };
		for (const ReportSection& section : report.sections)
		{
			markdown += "\n## " + section.heading + "\n\n";
			if (!section.text.empty())
				markdown += section.text + (section.text.back() == '\n' ? "\n" : "\n\n");
			Json entry = { { "heading", section.heading } };
			if (section.hasView)
			{
				const ExplainView& view = section.view;
				if (!view.summary.empty())
					markdown += view.summary + "\n\n";
				markdown += "![" + AltText(view.title) + "](data:image/svg+xml;base64," + Base64(ExportSvg(FigureOf(view), colors)) + ")\n\n";
				for (const std::string& note : view.notes)
					markdown += "> " + note + "\n";
				if (!view.notes.empty())
					markdown += "\n";
				entry["view"] = ExplainToJson(view);
			}
			data["sections"].push_back(std::move(entry));
		}
		return (markdown + "<details><summary>Data</summary>\n\n```rs-report\n" + data.dump(1) + "\n```\n\n</details>\n");
	}

	Json ReportDataFromMarkdown(std::string_view markdown)
	{
		const size_t start = markdown.rfind("```rs-report\n");
		if (start == std::string_view::npos)
			return nullptr;
		const size_t from = start + 13;
		const size_t end = markdown.find("\n```", from);
		if (end == std::string_view::npos)
			return nullptr;
		Json data = Json::parse(markdown.substr(from, end - from), nullptr, false);
		return data.is_discarded() ? Json(nullptr) : data;
	}
}

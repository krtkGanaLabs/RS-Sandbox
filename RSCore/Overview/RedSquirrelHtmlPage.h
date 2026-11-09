#pragma once

#include <string>
#include <vector>

namespace redsquirrel
{
	// rs-html v1: the HTML a model or an agent may write for the Atlas. A page is a fragment of plain structure
	// (paragraphs, headings, lists, tables, code, emphasis) with class and a few style properties, plus the only extra
	// capabilities RedSquirrel adds, declared here and nowhere else:
	//   <rs-card size="wide|half|small" title="...">  a card on the Atlas grid (12 columns: 12, 6, 4)
	//   <rs-link page="overview:|file:path|note:id|team:id">  opens that Atlas page
	//   <rs-code name="Qualified::Name">  opens that code page
	//   <rs-img src="repo/relative.png" alt="...">  a picture from the repository
	// Anything else (script, style, links out, event attributes, url(...)) is removed before the page is drawn.
	std::string HtmlSchemaText();

	struct CleanedHtml
	{
		std::string html;                   // plain HTML for the viewer: rs-card a div, rs-link and rs-code links with rs: addresses
		std::vector<std::string> removed;   // what was taken out, once each: "script", "attribute onclick", "style url(...)"
	};

	// Keeps what rs-html v1 allows and turns the RedSquirrel elements into plain HTML for the viewer. Links become
	// rs:page:<key> and rs:code:<name>; the viewer hands them to the app and never follows anything itself.
	CleanedHtml CleanHtml(const std::string& html);

	// True when the text is an HTML page rather than Markdown: it starts (after blank space) with a tag or <!DOCTYPE.
	bool LooksLikeHtml(const std::string& text);
}

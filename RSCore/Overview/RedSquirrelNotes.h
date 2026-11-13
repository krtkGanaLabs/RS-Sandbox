#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelGraphLayout.h"

namespace redsquirrel
{
	// One page of the Atlas kept as Markdown: imported from an agent, saved from the notebook, or a
	// review. Kept until the person removes it.
	struct NoteInfo
	{
		std::string id;          // the file name without .md
		std::string title;
		std::string kind;        // imported, saved, review
		std::string date;        // YYYY-MM-DD
		std::string firstLine;   // the first sentence under the title
		std::size_t bytes = 0;
	};

	// Notes of one repository, as plain .md files in a folder: readable without RedSquirrel, shared by
	// copying the file. The header block on top (kind, title, date) is what the list shows.
	class NoteStore
	{
	public:
		explicit NoteStore(std::filesystem::path folder);
		std::vector<NoteInfo> List() const;               // newest first
		// Saves the Markdown as a new note; the title comes from the first "# " heading when empty.
		// Returns the id, empty on failure.
		std::string Save(const std::string& kind, const std::string& markdown, const std::string& title = {});
		std::string Read(const std::string& id) const;    // without the header block
		// Replaces a note's text and keeps its kind and date; the title follows the first "# " heading. False on failure.
		bool Update(const std::string& id, const std::string& markdown);
		bool Remove(const std::string& id);
		const std::filesystem::path& Folder() const { return folder; }

	private:
		std::filesystem::path folder;
	};

	// The Markdown an agent sent back, made ready for the Atlas: the outer ``` fence taken off when the
	// whole answer is one block, and talk before the first heading dropped.
	// It also drops NUL and every other control character except newline and tab. Markdown or HTML in the text stays plain text:
	// the Atlas shows a note as text, and HTML pages go through CleanHtml's allow-list.
	std::string CleanImported(const std::string& answer);

	// One import (a file or the text of a call) is refused above this size.
	constexpr std::size_t kMaxImportedBytes = 1024 * 1024;

	// Pictures and links in a document point from the document's own folder; in the Atlas they point from the
	// repository's root. Rewrites each relative ![alt](path) and [words](path#anchor) so they still work once the page
	// lives elsewhere (outside the repository: the full path). Web addresses, anchors and full paths stay as they are.
	std::string PathsFromRoot(const std::string& markdown, const std::filesystem::path& documentFolder, const std::filesystem::path& root);

	// A page of the Atlas as Markdown, the same layout as on screen: title, sentences, sections as lists
	// with links (path#Lline), the layers as a Mermaid flowchart, the class grid as a table, code in a block.
	std::string AtlasPageToMarkdown(const AtlasPage& page);

	struct BundlePage
	{
		std::string title;
		std::string markdown;
	};
	// Several pages as one file: a contents list on top, each page under its own "# " heading with an
	// anchor. SplitBundle gives the pages back.
	std::string BundleMarkdown(const std::string& title, const std::vector<BundlePage>& pages);
	std::vector<BundlePage> SplitBundle(const std::string& bundle);

	// "≈ 67K" for a size in bytes, rounded up with a margin, so the text is never bigger than it says.
	std::string SizeLabel(std::size_t bytes);
	// About how many tokens a model counts for this many bytes of English and code.
	std::size_t TokensFor(std::size_t bytes);

	// A Mermaid flowchart ("flowchart TD" / "graph LR", nodes A[text], A(text), A{text}, A((text)),
	// edges -->, ---, -.->, ==> with |labels|) as a figure laid out in layers. Other diagram kinds and
	// lines it does not understand give an error, so the caller shows the code instead.
	GraphFigure MermaidFigure(const std::string& source, std::string& error);
}

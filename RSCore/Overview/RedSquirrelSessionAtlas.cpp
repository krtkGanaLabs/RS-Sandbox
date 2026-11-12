#include "RedSquirrelSessionAtlas.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <utility>

#include "RedSquirrelCppParser.h"
#include "RedSquirrelFileRules.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"

namespace redsquirrel
{
	namespace
	{
		struct GitText
		{
			bool ok = false;
			std::string text;
		};

		GitText Git(const std::filesystem::path& root, std::vector<std::string> arguments)
		{
			arguments.insert(arguments.begin(), { "-c", "core.pager=", "-c", "core.quotePath=false" });
			const ProcessResult run = RunProcess("git", arguments, root);
			return { run.Succeeded(), run.Succeeded() ? run.output : run.errors };
		}

		std::string FirstLine(const std::string& text)
		{
			return text.substr(0, text.find_first_of("\r\n"));
		}

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(std::move(line));
			}
			return lines;
		}

		bool IsCode(const std::string& relPath)
		{
			const Language language = LanguageFor(relPath);
			return (language == Language::Cpp || language == Language::C || language == Language::Header);
		}

		bool IsListed(const std::string& kind)
		{
			return (kind == "class" || kind == "struct" || kind == "template" || kind == "function" || kind == "method");
		}

		std::string ShortName(const std::string& qualifiedName)
		{
			const std::size_t colons = qualifiedName.rfind("::");
			return (colons == std::string::npos ? qualifiedName : qualifiedName.substr(colons + 2));
		}

		std::string FileName(const std::string& relPath)
		{
			const std::size_t slash = relPath.rfind('/');
			return (slash == std::string::npos ? relPath : relPath.substr(slash + 1));
		}

		std::string DefaultBase(const std::filesystem::path& root)
		{
			for (const char* candidate : { "main", "master", "origin/main", "origin/master", "develop", "origin/develop" })
				if (Git(root, { "rev-parse", "--verify", "--quiet", candidate }).ok)
					return candidate;
			return std::string();
		}

		constexpr long long kMaxBlobBytes = 2 * 1024 * 1024;   // larger files are listed as changed, not read

		// One side of a changed file, or why it was not read: git failed (never parse its error text), too big, an LFS
		// pointer, or binary. An empty blob id is the side that does not exist.
		bool ReadBlob(const std::filesystem::path& root, const std::string& blob, std::string& text, std::string& skipped)
		{
			text.clear();
			if (blob.empty())
				return true;
			const GitText size = Git(root, { "cat-file", "-s", blob });
			if (!size.ok)
				return false;
			if (std::atoll(FirstLine(size.text).c_str()) > kMaxBlobBytes)
			{
				skipped = "larger than 2 MB";
				return true;
			}
			const GitText content = Git(root, { "cat-file", "blob", blob });
			if (!content.ok)
				return false;
			if (content.text.rfind("version https://git-lfs", 0) == 0)
				skipped = "a Git LFS pointer";
			else if (content.text.find('\0', 0) < (std::min)(content.text.size(), static_cast<std::size_t>(8000)))
				skipped = "binary";
			else
				text = content.text;
			return true;
		}

		// False when git could not give a side; the file then stays out of the overlay.
		bool ReadFile(const std::filesystem::path& root, SessionFile& file)
		{
			std::string baseSource;
			std::string headSource;
			if (!ReadBlob(root, file.baseBlob, baseSource, file.skipped) || !ReadBlob(root, file.headBlob, headSource, file.skipped))
				return false;
			if (!file.skipped.empty())
				return true;   // owned as changed, with nothing parsed
			file.changes = CompareParsedFiles(file.relPath, baseSource, headSource);
			file.headLines = Lines(headSource);
			if (headSource.empty())
				return true;
			CppParser parser;
			const ParsedFile parsed = parser.Parse(file.relPath, headSource, LanguageFor(file.relPath));
			for (const SymbolInfo& symbol : parsed.symbols)
			{
				const std::string kind = SymbolKindName(symbol.kind);
				if (symbol.isDefinition && IsListed(kind))
					file.headSymbols.push_back({ symbol.qualifiedName, symbol.name, kind, symbol.span.startLine, symbol.span.endLine, symbol.signature });
			}
			return true;
		}

		// A name asked for matches a changed symbol by its whole qualified name; a short name (no "::") matches by its
		// last part. "Other::Run" never matches a changed "Foo::Run".
		bool NameMatches(const std::string& asked, const std::string& changed)
		{
			if (asked.find("::") != std::string::npos)
				return (asked == changed);
			return (asked == changed || ShortName(changed) == asked);
		}

		const ChangedSymbol* FindChange(const SessionOverlay& overlay, const std::string& name, const SessionFile** where)
		{
			for (const auto& [path, file] : overlay.files)
				for (const ChangedSymbol& change : file.changes)
					if (NameMatches(name, change.qualifiedName))
					{
						*where = &file;
						return &change;
					}
			return nullptr;
		}

		AtlasBanner SessionBanner(const SessionOverlay& overlay, const std::string& what)
		{
			return { "watch", "This session", what + " in `" + overlay.head + "` (its last commit, " + overlay.headCommit.substr(0, 9)
				+ ") since `" + overlay.mergeBase.substr(0, 9) + "`. The other pages are the global Atlas." };
		}
	}

	bool SessionOverlay::ChangesSymbol(const std::string& qualifiedName) const
	{
		if (symbols.count(qualifiedName) > 0)
			return true;
		return std::any_of(symbols.begin(), symbols.end(), [&qualifiedName](const std::string& changed) { return NameMatches(qualifiedName, changed); });
	}

	bool SessionOverlay::Owns(const std::string& kind, const std::string& name) const
	{
		if (kind == "file")
			return ChangesFile(name);
		if (kind == "symbol" || kind == "function" || kind == "class" || kind == "method")
			return ChangesSymbol(name);
		return false;   // overview, modules, notes: the global ones
	}

	SessionOverlay BuildSessionOverlay(const std::filesystem::path& root, const std::string& sessionId, const std::string& repositoryId,
		const std::string& base, const std::string& head, const SessionOverlay* previous, const std::atomic<bool>* cancel)
	{
		SessionOverlay overlay;
		overlay.sessionId = sessionId;
		overlay.repositoryId = repositoryId;
		overlay.head = head.empty() ? std::string("HEAD") : head;
		overlay.base = base.empty() ? DefaultBase(root) : base;
		if (overlay.base.empty() || !IsSafeRef(overlay.base) || !IsSafeRef(overlay.head))
		{
			overlay.error = overlay.base.empty() ? "No main or master branch to compare with" : "Not a branch or commit name";
			return overlay;
		}
		const GitText mergeBase = Git(root, { "merge-base", overlay.base, overlay.head });
		const GitText headCommit = Git(root, { "rev-parse", overlay.head });
		if (!mergeBase.ok || !headCommit.ok)
		{
			overlay.error = "git could not compare " + overlay.base + " and " + overlay.head + ": " + FirstLine(mergeBase.ok ? headCommit.text : mergeBase.text);
			return overlay;
		}
		overlay.mergeBase = FirstLine(mergeBase.text);
		overlay.headCommit = FirstLine(headCommit.text);
		// --raw names both blobs of each file, so a file whose blobs did not move since the last overlay is carried over.
		// -z: paths come as they are (no quoting), each field ended by a NUL.
		const GitText raw = Git(root, { "diff", "--raw", "-z", "--no-abbrev", "-M", overlay.mergeBase, overlay.headCommit });
		if (!raw.ok)
		{
			overlay.error = "git diff failed: " + FirstLine(raw.text);
			return overlay;
		}
		std::vector<std::string> fields;
		for (std::size_t from = 0; from < raw.text.size();)
		{
			const std::size_t nul = raw.text.find('\0', from);
			fields.push_back(raw.text.substr(from, nul == std::string::npos ? std::string::npos : nul - from));
			if (nul == std::string::npos)
				break;
			from = nul + 1;
		}
		std::vector<std::string> unreadable;
		for (std::size_t at = 0; at < fields.size();)
		{
			if (cancel != nullptr && cancel->load())
			{
				overlay.error = "Stopped";
				return overlay;
			}
			const std::string& line = fields[at++];
			if (line.empty() || line.front() != ':')
				continue;
			std::istringstream meta(line);
			std::string oldMode, newMode, oldBlob, newBlob, status;
			meta >> oldMode >> newMode >> oldBlob >> newBlob >> status;
			if (status.empty() || at >= fields.size())
				break;
			SessionFile file;
			file.status = status.front();
			file.oldPath = fields[at++];
			const bool twoPaths = file.status == 'R' || file.status == 'C';
			if (twoPaths && at >= fields.size())
				break;
			file.relPath = twoPaths ? fields[at++] : file.oldPath;
			if (!IsCode(file.relPath) && !IsCode(file.oldPath))
				continue;
			const bool noBlob = oldBlob.find_first_not_of('0') == std::string::npos;
			file.baseBlob = noBlob || file.status == 'A' ? std::string() : oldBlob;
			file.headBlob = file.status == 'D' ? std::string() : newBlob;
			const SessionFile* known = nullptr;
			if (previous != nullptr)
				if (const auto found = previous->files.find(file.relPath); found != previous->files.end()
					&& found->second.baseBlob == file.baseBlob && found->second.headBlob == file.headBlob && found->second.status == file.status)
					known = &found->second;
			if (known != nullptr)
			{
				file = *known;
				++overlay.reused;
			}
			else if (ReadFile(root, file))
				++overlay.rebuilt;
			else
			{
				unreadable.push_back(file.relPath);   // nothing of git's error text is parsed or kept
				continue;
			}
			for (const ChangedSymbol& change : file.changes)
				overlay.symbols.insert(change.qualifiedName);
			// A renamed file's old path is the session's too: there it is gone.
			if (file.status == 'R' && file.oldPath != file.relPath && IsCode(file.oldPath))
			{
				SessionFile gone;
				gone.relPath = file.oldPath;
				gone.oldPath = file.oldPath;
				gone.status = 'D';
				gone.renamedTo = file.relPath;
				gone.baseBlob = file.baseBlob;
				overlay.files.emplace(gone.relPath, std::move(gone));
			}
			overlay.files.emplace(file.relPath, std::move(file));
		}
		if (!unreadable.empty())
			overlay.warning = "git could not read " + std::to_string(unreadable.size()) + (unreadable.size() == 1 ? " file" : " files")
				+ " of the session (first: " + unreadable.front() + "); they show the global page";
		Log(LogLevel::Info, "Session Atlas " + sessionId + ": " + std::to_string(overlay.files.size()) + " changed files, " +
			std::to_string(overlay.rebuilt) + " read, " + std::to_string(overlay.reused) + " carried over");
		return overlay;
	}

	AtlasPage SessionPage(const AtlasPage& global, const SessionOverlay& overlay, const std::string& kind, const std::string& name)
	{
		if (!overlay.Owns(kind, name))
			return global;
		AtlasPage page = global;
		if (kind == "file")
		{
			const SessionFile& file = overlay.files.at(name);
			if (!page.error.empty() || page.kind.empty() || file.status == 'A')
			{
				page = AtlasPage();
				page.kind = "file";
				page.name = name;
				page.title = FileName(name);
				page.relPath = name;
				page.location = { { "overview", "", "Overview", "", "", "", 0 }, { "file", name, FileName(name), "", "", name, 0 } };
			}
			const char* what = file.status == 'A' ? "Added" : file.status == 'D' ? "Removed" : file.status == 'R' ? "Renamed" : "Changed";
			if (!file.renamedTo.empty())
				page.banners.insert(page.banners.begin(), { "watch", "Renamed", "In this session the file is `" + file.renamedTo + "`." });
			if (!file.skipped.empty())
				page.banners.insert(page.banners.begin(), { "watch", "Not read", "Changed in this session, but not read: " + file.skipped + "." });
			page.banners.insert(page.banners.begin(), SessionBanner(overlay, std::string(what)
				+ (file.changes.empty() ? std::string() : ", " + std::to_string(file.changes.size()) + (file.changes.size() == 1 ? " symbol" : " symbols"))));
			AtlasSection changed{ "session", "Changed in this session", "Symbol by symbol, from the merge base to the session's head.", {}, 0, "" };
			for (const ChangedSymbol& change : file.changes)
				changed.rows.push_back({ "symbol", change.qualifiedName, change.qualifiedName, SymbolChangeName(change.change),
					"", file.relPath, change.headLine != 0 ? change.headLine : change.baseLine });
			// What the file defines at the head, instead of what the checked-out tree has.
			for (AtlasSection& section : page.sections)
				if (section.id == "inside")
				{
					section.rows.clear();
					section.hidden = 0;
					section.note = "At the session's head.";
					for (const SessionSymbol& symbol : file.headSymbols)
						section.rows.push_back({ "symbol", symbol.qualifiedName, symbol.qualifiedName,
							symbol.kind + " · " + std::to_string(symbol.endLine - symbol.startLine + 1) + " lines", "", file.relPath, symbol.startLine });
				}
			if (file.status == 'D')
				page.sections.clear();
			page.sections.insert(page.sections.begin(), std::move(changed));
			page.error.clear();
			return page;
		}
		const SessionFile* file = nullptr;
		const ChangedSymbol* change = FindChange(overlay, name, &file);
		if (change == nullptr)
			return page;
		if (!page.error.empty() || page.kind.empty() || change->change == SymbolChange::Added)
		{
			page = AtlasPage();
			page.kind = change->kind.empty() ? std::string("function") : change->kind;
			page.name = change->qualifiedName;
			page.title = change->name.empty() ? ShortName(change->qualifiedName) : change->name;
			page.location = { { "overview", "", "Overview", "", "", "", 0 }, { "file", file->relPath, FileName(file->relPath), "", "", file->relPath, 0 } };
		}
		page.relPath = file->relPath;
		page.line = change->headLine != 0 ? change->headLine : change->baseLine;
		page.banners.insert(page.banners.begin(), SessionBanner(overlay, std::string("`") + SymbolChangeName(change->change) + "`"));
		AtlasSection changed{ "session", "Changed in this session", "", {}, 0, "" };
		if (!change->baseSignature.empty() || !change->headSignature.empty())
			changed.rows.push_back({ "note", "", change->headSignature.empty() ? change->baseSignature : change->headSignature,
				change->baseSignature != change->headSignature && !change->baseSignature.empty() ? "was " + change->baseSignature : std::string(), "", "", 0 });
		if (!change->detail.empty())
			changed.rows.push_back({ "note", "", change->detail, "", "", "", 0 });
		page.sections.insert(page.sections.begin(), std::move(changed));
		// The code at the head, when the function is still there.
		for (const SessionSymbol& symbol : file->headSymbols)
			if (symbol.qualifiedName == change->qualifiedName && symbol.startLine > 0 && symbol.endLine >= symbol.startLine
				&& static_cast<std::size_t>(symbol.endLine) <= file->headLines.size())
			{
				page.code.assign(file->headLines.begin() + (symbol.startLine - 1), file->headLines.begin() + symbol.endLine);
				page.codeFirstLine = symbol.startLine;
				page.codeCut = false;
				break;
			}
		page.error.clear();
		return page;
	}

	const AtlasWritten* SessionText(const AtlasWrittenStore& global, const AtlasWrittenStore& session, const SessionOverlay& overlay,
		const std::string& slotId)
	{
		if (slotId.rfind("file:", 0) == 0 && overlay.ChangesFile(slotId.substr(5)))
			return session.Get(slotId);   // nothing yet means: written for the session, never over the global text
		return global.Get(slotId);
	}

	std::filesystem::path SessionAtlasFile(const std::filesystem::path& dataFolder, const std::string& repositoryId, const std::string& sessionId)
	{
		std::string safe;
		for (const char character : sessionId)
			safe += std::isalnum(static_cast<unsigned char>(character)) ? character : '_';
		return (dataFolder / "Atlas" / repositoryId / "sessions" / (safe + ".json"));
	}

	std::shared_ptr<const SessionOverlay> SessionAtlasCache::Get(const std::string& sessionId) const
	{
		std::lock_guard<std::mutex> lock(mutex);
		const auto found = overlays.find(sessionId);
		return (found == overlays.end() ? nullptr : found->second);
	}

	void SessionAtlasCache::Put(std::shared_ptr<const SessionOverlay> overlay)
	{
		if (!overlay)
			return;
		std::lock_guard<std::mutex> lock(mutex);
		overlays[overlay->sessionId] = std::move(overlay);
	}

	void SessionAtlasCache::Forget(const std::string& sessionId)
	{
		std::lock_guard<std::mutex> lock(mutex);
		overlays.erase(sessionId);
	}
}

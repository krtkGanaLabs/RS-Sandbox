#include "RedSquirrelIndexPipeline.h"

#include <chrono>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <unordered_set>

#include "RedSquirrelCppParser.h"
#include "RedSquirrelDocumentSplitter.h"
#include "RedSquirrelFactsCodec.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelIndexParallel.h"
#include "RedSquirrelIndexVersion.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelResolver.h"
#include "RedSquirrelSharedIndex.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	namespace
	{
		struct RunCancelled {};

		bool ReadWholeFile(const std::filesystem::path& file, std::string& content)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream)
				return false;
			std::ostringstream buffer;
			buffer << stream.rdbuf();
			content = buffer.str();
			return true;
		}

		// One line per symbol that says what a change to it would be: its signature and its length in lines.
		std::string SymbolShape(const std::string& signature, int startLine, int endLine, bool isDefinition)
		{
			return (signature + "#" + std::to_string(endLine - startLine) + (isDefinition ? "d" : "u"));
		}

		using ShapesByName = std::map<std::string, std::vector<std::string>>;   // "kind|qualifiedName" to the shapes under it

		void DiffSymbols(const std::string& path, ShapesByName before, ShapesByName after, std::vector<IndexSymbolChange>& out)
		{
			for (auto& [name, shapes] : after)
			{
				const std::size_t bar = name.find('|');
				const std::string kind = name.substr(0, bar);
				const std::string qualifiedName = name.substr(bar + 1);
				std::sort(shapes.begin(), shapes.end());
				const auto old = before.find(name);
				if (old == before.end())
				{
					out.push_back({ IndexSymbolChangeKind::Added, kind, qualifiedName, path });
					continue;
				}
				std::sort(old->second.begin(), old->second.end());
				if (old->second != shapes)
					out.push_back({ IndexSymbolChangeKind::Changed, kind, qualifiedName, path });
				before.erase(old);
			}
			for (const auto& [name, shapes] : before)
			{
				const std::size_t bar = name.find('|');
				out.push_back({ IndexSymbolChangeKind::Removed, name.substr(0, bar), name.substr(bar + 1), path });
			}
		}

		ShapesByName ShapesOf(const std::vector<SymbolRecord>& symbols)
		{
			ShapesByName shapes;
			for (const SymbolRecord& symbol : symbols)
				shapes[symbol.kind + "|" + symbol.qualifiedName].push_back(SymbolShape(symbol.signature, symbol.startLine, symbol.endLine, symbol.isDefinition));
			return shapes;
		}

		// Writes `items` in pieces that each take about kChunkMilliseconds, so the writer and the other readers get a turn
		// between them (threading model, rule 4). The piece size follows the time the last piece took. Items are moved out
		// of the list. A cancel between pieces ends the run; what is written stays consistent because a file's parse status
		// is set last, and a file not marked Ok is parsed again by the next run. Returns the sum of what `write` returns.
		constexpr double kChunkMilliseconds = 200.0;

		template <class Item, class Write>
		int WriteInChunks(std::vector<Item>& items, const std::atomic<bool>* cancel, Write write)
		{
			int total = 0;
			std::size_t pieceSize = 64;
			std::size_t at = 0;
			while (at < items.size())
			{
				if (cancel != nullptr && cancel->load())
					throw RunCancelled{};
				const std::size_t end = (std::min)(items.size(), at + pieceSize);
				std::vector<Item> piece(std::make_move_iterator(items.begin() + static_cast<std::ptrdiff_t>(at)),
					std::make_move_iterator(items.begin() + static_cast<std::ptrdiff_t>(end)));
				const auto began = std::chrono::steady_clock::now();
				total += write(piece);
				const double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
				if (milliseconds > kChunkMilliseconds)
					pieceSize = (std::max<std::size_t>)(1, pieceSize / 2);
				else if (milliseconds < kChunkMilliseconds / 2.0)
					pieceSize = (std::min<std::size_t>)(2048, pieceSize * 2);
				at = end;
			}
			return total;
		}

		bool ContentChanged(const ScannedFile& file, const std::unordered_map<std::string, StoredFileState>& stored)
		{
			const auto found = stored.find(file.id);
			if (found == stored.end() || found->second.sha256 != file.sha256)
				return true;
			const ParseStatus status = found->second.parseStatus;
			return status == ParseStatus::Pending || status == ParseStatus::Failed;   // a run stopped half way
		}
	}

	std::string IndexStageLabel(const std::string& stage)
	{
		if (stage == "queued")
			return "Waiting to start";
		if (stage == "scanning")
			return "Looking for files";
		if (stage == "parsing")
			return "Parsing";
		if (stage == "documents")
			return "Reading documents";
		if (stage == "resolving")
			return "Linking calls";
		if (stage == "graph")
			return "Saving the links";
		if (stage == "completed")
			return "Saving";
		return stage;
	}

	IndexRun IndexPipeline::Run(const RepositoryRecord& repository, const IndexOptions& options,
		const IndexProgressCallback& progress, const std::atomic<bool>* cancel)
	{
		IndexRun run = stores.runs.Start(repository.id, CppParser::kBackend);
		const auto started = std::chrono::steady_clock::now();
		const auto seconds = [&] { return std::to_string(std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()).substr(0, 5); };
		const auto report = [&](const char* stage, int done, int total)
		{
			// Each phase in the log with the time so far: a run that stalls shows where.
			Log(LogLevel::Info, "Index " + repository.name + ": " + stage + " after " + seconds() + " s");
			if (progress)
				progress({ stage, done, total });
		};
		const auto checkCancel = [&]
		{
			if (cancel && cancel->load())
				throw RunCancelled{};
		};
		const auto setStatus = [&](IndexStatus status)
		{
			run.status = status;
			stores.runs.Save(run);
		};
		try
		{
			const std::filesystem::path root = FromUtf8(repository.rootPath);
			setStatus(IndexStatus::Scanning);
			report("scanning", 0, 0);
			ScanResult scan = ScanRepository(repository.id, root, FileRules(settings), settings.maxFileBytes);
			if (options.maxFiles > 0 && static_cast<int>(scan.files.size()) > options.maxFiles)
				scan.files.resize(static_cast<std::size_t>(options.maxFiles));
			checkCancel();

			// Compare with what is stored before saving the scan, or every file would look unchanged.
			const std::unordered_map<std::string, StoredFileState> stored = stores.files.StoredStates(repository.id);
			const std::unordered_map<std::string, std::string> factVersions = stores.facts.ParserVersions(repository.id);
			std::vector<const ScannedFile*> codeFiles;
			std::vector<const ScannedFile*> codeTargets;
			std::vector<const ScannedFile*> documentTargets;
			std::unordered_set<std::string> presentIds;
			std::unordered_map<std::string, std::string> fileIdByPath;
			for (const ScannedFile& file : scan.files)
			{
				presentIds.insert(file.id);
				fileIdByPath[file.relPath] = file.id;
				const bool changed = options.full || ContentChanged(file, stored);
				if (CppParser::Supports(file.language))
				{
					codeFiles.push_back(&file);
					const auto version = factVersions.find(file.id);
					if (changed || version == factVersions.end() || !ParserVersionAccepted(version->second))
						codeTargets.push_back(&file);
				}
				else if (IsDocument(file.language) && changed)
					documentTargets.push_back(&file);
			}
			IndexChange change;
			change.repositoryId = repository.id;
			std::vector<IndexSymbolChange> symbolChanges;
			if (onChange)
			{
				for (const ScannedFile* file : codeTargets)
					(stored.count(file->id) ? change.filesChanged : change.filesAdded).push_back(file->relPath);
				for (const ScannedFile* file : documentTargets)
					(stored.count(file->id) ? change.filesChanged : change.filesAdded).push_back(file->relPath);
				// Files that left: their symbols and path are read now, before the rows go.
				for (const auto& [fileId, state] : stored)
					if (presentIds.count(fileId) == 0)
					{
						const std::optional<FileRecord> gone = stores.files.Get(fileId);
						if (!gone)
							continue;
						change.filesRemoved.push_back(gone->relPath);
						if (CppParser::Supports(LanguageFor(gone->relPath)))
							DiffSymbols(gone->relPath, ShapesOf(stores.symbols.ForFile(fileId)), {}, symbolChanges);
					}
			}
			stores.files.Save(repository.id, scan.files);
			const std::vector<std::string> removed = stores.files.RemoveMissing(repository.id, presentIds);
			stores.documents.RemoveForFiles(removed);   // the search table has no foreign key
			run.filesTotal = static_cast<int>(scan.files.size());
			stores.runs.Save(run);
			Log(LogLevel::Info, "Indexing " + repository.name + ": " + std::to_string(scan.files.size()) + " files, " +
				std::to_string(codeTargets.size()) + " to parse, " + std::to_string(documentTargets.size()) + " documents");

			// A newer resolver makes different links from the same facts, so it resolves again once.
			const bool graphChanged = options.full || !codeTargets.empty() || !removed.empty() ||
				!ResolverVersionAccepted(stores.graph.ResolverVersion(repository.id));
			std::vector<ParsedFile> shared = TakeFromSharedIndex(root, codeTargets, options.seed.get());
			run.filesReused = static_cast<int>(shared.size());

			setStatus(IndexStatus::Parsing);
			ParseOutcome outcome = ParseAll(root, codeTargets, progress, cancel);
			checkCancel();
			for (ParsedFile& file : shared)
			{
				outcome.statuses.push_back({ fileIdByPath.at(file.relPath), ParseStatus::Ok, "" });
				outcome.parsed.push_back(std::move(file));
			}
			run.filesParsed = static_cast<int>(outcome.parsed.size());
			run.filesFailed = outcome.failed;
			if (onChange)
			{
				// Compared with what is stored, before it is replaced. A new file has nothing to compare with: all its symbols are new.
				for (const ParsedFile& file : outcome.parsed)
				{
					ShapesByName after;
					for (const SymbolInfo& symbol : file.symbols)
						after[std::string(SymbolKindName(symbol.kind)) + "|" + symbol.qualifiedName].push_back(
							SymbolShape(symbol.signature, symbol.span.startLine, symbol.span.endLine, symbol.isDefinition));
					const std::string& fileId = fileIdByPath.at(file.relPath);
					DiffSymbols(file.relPath, stored.count(fileId) ? ShapesOf(stores.symbols.ForFile(fileId)) : ShapesByName(), std::move(after), symbolChanges);
				}
			}
			// The facts the stored links were made from, taken before they are replaced: only with them can a later step tell
			// which files a change reaches. Not for a full run, a new or a removed file (those change what a path means),
			// or a graph of another resolver version.
			std::unordered_map<std::string, std::string> previousFacts;
			bool linkPartly = graphChanged && !options.full && removed.empty() && !outcome.parsed.empty() &&
				std::all_of(scan.files.begin(), scan.files.end(), [&stored](const ScannedFile& file) { return (stored.count(file.id) > 0); }) &&
				stores.graph.ResolverVersion(repository.id) == Resolver::kVersion;
			if (linkPartly)
			{
				std::vector<std::string> parsedIds;
				for (const ParsedFile& file : outcome.parsed)
					parsedIds.push_back(fileIdByPath.at(file.relPath));
				previousFacts = stores.facts.ForFiles(repository.id, parsedIds);
				linkPartly = (previousFacts.size() == parsedIds.size());
			}
			run.symbolsWritten = SaveSymbols(repository.id, outcome.parsed, fileIdByPath, cancel);
			SaveFacts(repository.id, outcome.parsed, fileIdByPath, cancel);
			if (graphChanged)
				stores.graph.ForgetResolverVersion(repository.id);   // the links no longer match the facts until they are written
			WriteInChunks(outcome.statuses, cancel, [this](std::vector<FileStatusUpdate>& piece) { stores.files.SetStatuses(piece); return 0; });

			report("documents", 0, static_cast<int>(documentTargets.size()));
			IndexDocuments(repository.id, root, documentTargets);
			checkCancel();

			if (graphChanged)
			{
				setStatus(IndexStatus::Resolving);
				report("resolving", 0, static_cast<int>(codeFiles.size()));
				run.edgesWritten = ResolveRepository(repository.id, outcome.parsed, codeFiles, fileIdByPath,
					[&] { checkCancel(); report("graph", 0, static_cast<int>(codeFiles.size())); },
					[&] { return (cancel != nullptr && cancel->load()); },
					[&](int done, int total)
					{
						// How far linking has come, about every 100 files; not logged, the log keeps the phase times.
						if (progress)
							progress({ "resolving", done, total });
					},
					[&](int done, int total)
					{
						// How many files' links are written, after each short part.
						if (progress)
							progress({ "graph", done, total });
					},
					linkPartly ? &previousFacts : nullptr, &run.filesLinked);
				checkCancel();   // Stop during linking or saving: nothing half-written stays
			}
			else
				run.edgesWritten = stores.graph.EdgeCount(repository.id);

			run.status = IndexStatus::Completed;
			run.finishedAt = NowUtc();
			stores.runs.Save(run);
			report("completed", run.filesParsed, run.filesParsed);
			if (onChange)
			{
				change.symbolsTotal = static_cast<int>(symbolChanges.size());
				if (symbolChanges.size() > static_cast<std::size_t>(IndexChange::kMaxSymbols))
					symbolChanges.resize(IndexChange::kMaxSymbols);
				change.symbols = std::move(symbolChanges);
				change.graphChanged = graphChanged;
				if (!change.Empty())
					onChange(change);
			}
		}
		catch (const RunCancelled&)
		{
			run.status = IndexStatus::Cancelled;
			run.finishedAt = NowUtc();
			stores.runs.Save(run);
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Error, "Index run failed for " + repository.name + ": " + error.what());
			run.status = IndexStatus::Failed;
			run.error = error.what();
			run.finishedAt = NowUtc();
			stores.runs.Save(run);
		}
		return run;
	}

	// Takes the targets whose content matches the shared index out of the list and returns their facts.
	std::vector<ParsedFile> IndexPipeline::TakeFromSharedIndex(const std::filesystem::path& root,
		std::vector<const ScannedFile*>& targets, const std::unordered_map<std::string, SharedFacts>* seed) const
	{
		std::vector<ParsedFile> taken;
		if (targets.empty() || (!settings.useSharedIndex && seed == nullptr))
			return taken;
		const std::unordered_map<std::string, SharedFacts> shared = settings.useSharedIndex
			? LoadSharedIndex(root / FromUtf8(settings.sharedIndexFolder)) : std::unordered_map<std::string, SharedFacts>();
		if (shared.empty() && (seed == nullptr || seed->empty()))
			return taken;
		// A file is taken when its content is the one the facts were made from, by a parser whose results still fit.
		const auto take = [](const std::unordered_map<std::string, SharedFacts>& from, const ScannedFile& file, ParsedFile& parsed)
		{
			const auto found = from.find(file.relPath);
			return (found != from.end() && found->second.sha256 == file.sha256 && ParserVersionAccepted(found->second.parserVersion) &&
				DecodeFacts(found->second.facts, parsed));
		};
		std::vector<const ScannedFile*> remaining;
		for (const ScannedFile* file : targets)
		{
			ParsedFile parsed;
			parsed.relPath = file->relPath;
			parsed.language = file->language;
			parsed.backend = CppParser::kBackend;
			parsed.parserVersion = CppParser::kVersion;
			if ((seed != nullptr && take(*seed, *file, parsed)) || take(shared, *file, parsed))
				taken.push_back(std::move(parsed));
			else
				remaining.push_back(file);
		}
		Log(LogLevel::Info, std::string(seed != nullptr ? "Pack" : "Shared index") + ": " + std::to_string(taken.size()) + " files taken, " +
			std::to_string(remaining.size()) + " to parse");
		targets = std::move(remaining);
		return taken;
	}

	TaskHub& IndexPipeline::HubToUse() const
	{
		return (hub != nullptr ? *hub : TaskHub::Instance());
	}

	int IndexPipeline::WorkerCount() const
	{
		// The pool decides how many cores background work may use; parse_threads in the settings still caps or sets it.
		const int poolThreads = (std::max)(1, HubToUse().Settings().backgroundThreads);
		return (settings.parseThreads > 0 ? settings.parseThreads : poolThreads);
	}

	// Two stages. A reader thread (IO) reads the files in order into a bounded queue; the caller and helper jobs on the
	// TaskHub pool take files from it and parse them (CPU). Results land in the slot of their file, so the order of the
	// outcome never depends on which thread was quicker. No store lock is held here at all.
	IndexPipeline::ParseOutcome IndexPipeline::ParseAll(const std::filesystem::path& root,
		const std::vector<const ScannedFile*>& targets, const IndexProgressCallback& progress,
		const std::atomic<bool>* cancel) const
	{
		struct Loaded
		{
			std::size_t index = 0;
			std::string content;
			bool readable = false;
		};
		struct Feed
		{
			std::mutex mutex;
			std::condition_variable hasItems;
			std::condition_variable hasRoom;
			std::deque<Loaded> items;
			std::size_t bytes = 0;
			bool finished = false;   // the reader has nothing more to add
			bool abandoned = false;  // the parsing side is gone: the reader stops
		};
		constexpr std::size_t kMaxQueuedFiles = 64;
		constexpr std::size_t kMaxQueuedBytes = 32u * 1024u * 1024u;

		std::vector<ParsedFile> parsedByTarget(targets.size());
		std::vector<FileStatusUpdate> statusByTarget(targets.size());
		std::atomic<int> done{ 0 };
		std::mutex progressMutex;
		Feed feed;
		feed.finished = targets.empty();   // nothing will be read

		std::jthread reader;
		struct Abandon
		{
			Feed& feed;
			~Abandon()
			{
				{
					std::lock_guard<std::mutex> lock(feed.mutex);
					feed.abandoned = true;
				}
				feed.hasRoom.notify_all();
			}
		} abandonOnExit{ feed };   // declared after the reader, so it runs first and the reader can end before it is joined
		if (!targets.empty())
			reader = std::jthread([&]
			{
				for (std::size_t index = 0; index < targets.size(); ++index)
				{
					if (cancel && cancel->load())
						break;
					Loaded loaded;
					loaded.index = index;
					loaded.readable = ReadWholeFile(root / FromUtf8(targets[index]->relPath), loaded.content);
					std::unique_lock<std::mutex> lock(feed.mutex);
					feed.hasRoom.wait(lock, [&] { return (feed.abandoned || feed.items.empty() || (feed.items.size() < kMaxQueuedFiles && feed.bytes < kMaxQueuedBytes)); });
					if (feed.abandoned)
						break;
					feed.bytes += loaded.content.size();
					feed.items.push_back(std::move(loaded));
					lock.unlock();
					feed.hasItems.notify_one();
				}
				{
					std::lock_guard<std::mutex> lock(feed.mutex);
					feed.finished = true;
				}
				feed.hasItems.notify_all();
			});

		const auto parseLoop = [&](std::size_t)
		{
			CppParser parser;   // tree-sitter parsers are not shared between threads
			for (;;)
			{
				Loaded loaded;
				{
					std::unique_lock<std::mutex> lock(feed.mutex);
					feed.hasItems.wait(lock, [&] { return (!feed.items.empty() || feed.finished); });
					if (feed.items.empty())
						return;
					loaded = std::move(feed.items.front());
					feed.items.pop_front();
					feed.bytes -= loaded.content.size();
				}
				feed.hasRoom.notify_one();
				if (cancel && cancel->load())
					return;
				const ScannedFile& file = *targets[loaded.index];
				if (!loaded.readable)
					statusByTarget[loaded.index] = { file.id, ParseStatus::Failed, "cannot read the file" };
				else
				{
					try
					{
						parsedByTarget[loaded.index] = parser.Parse(file.relPath, loaded.content, file.language);
						const ParsedFile& parsed = parsedByTarget[loaded.index];
						statusByTarget[loaded.index] = { file.id, parsed.HasErrors() ? ParseStatus::Partial : ParseStatus::Ok,
							parsed.HasErrors() ? parsed.diagnostics.front().message : std::string() };
					}
					catch (const std::exception& error)
					{
						statusByTarget[loaded.index] = { file.id, ParseStatus::Failed, std::string("parser error: ") + error.what() };
					}
				}
				const int finished = ++done;
				if (progress && finished % 200 == 0)
				{
					std::lock_guard<std::mutex> lock(progressMutex);
					progress({ "parsing", finished, static_cast<int>(targets.size()) });
				}
			}
		};
		const int workers = (std::max)(1, (std::min)(WorkerCount(), static_cast<int>((std::min)(targets.size(), static_cast<std::size_t>(64)))));
		// Every slot runs the same loop until the reader is done; the caller always takes one, so a busy pool only slows it down.
		// If it throws, abandonOnExit and the reader's join run on the way out.
		ParallelForOnHub(HubToUse(), static_cast<std::size_t>(workers), workers - 1, nullptr, parseLoop, "Parse files");

		ParseOutcome outcome;
		for (std::size_t index = 0; index < targets.size(); ++index)
		{
			if (statusByTarget[index].fileId.empty())
				continue;   // cancelled before this file
			if (statusByTarget[index].status == ParseStatus::Failed)
				++outcome.failed;
			else
				outcome.parsed.push_back(std::move(parsedByTarget[index]));
			outcome.statuses.push_back(std::move(statusByTarget[index]));
		}
		return outcome;
	}

	int IndexPipeline::SaveSymbols(const std::string& repositoryId, const std::vector<ParsedFile>& parsed,
		const std::unordered_map<std::string, std::string>& fileIdByPath, const std::atomic<bool>* cancel)
	{
		std::vector<FileSymbols> batches;
		batches.reserve(parsed.size());
		for (const ParsedFile& file : parsed)
		{
			FileSymbols batch{ fileIdByPath.at(file.relPath), {} };
			for (const SymbolInfo& symbol : file.symbols)
			{
				const char* kind = SymbolKindName(symbol.kind);
				batch.symbols.push_back({ SymbolId(batch.fileId, symbol.qualifiedName, kind, symbol.span.startLine), repositoryId,
					batch.fileId, kind, symbol.name, symbol.qualifiedName, symbol.span.startLine, symbol.span.endLine,
					symbol.signature, "", symbol.isDefinition });
			}
			batches.push_back(std::move(batch));
		}
		return WriteInChunks(batches, cancel, [this](std::vector<FileSymbols>& piece) { return stores.symbols.ReplaceForFiles(piece); });
	}

	void IndexPipeline::SaveFacts(const std::string& repositoryId, const std::vector<ParsedFile>& parsed,
		const std::unordered_map<std::string, std::string>& fileIdByPath, const std::atomic<bool>* cancel)
	{
		// Encoding is per file and in memory: on the pool, no store lock held. Then written in pieces.
		std::vector<FileFacts> facts(parsed.size());
		ParallelForOnHub(HubToUse(), parsed.size(), WorkerCount() - 1, cancel, [&](std::size_t index)
		{
			facts[index] = { fileIdByPath.at(parsed[index].relPath), CppParser::kVersion, EncodeFacts(parsed[index]) };
		}, "Encode facts");
		if (cancel != nullptr && cancel->load())
			throw RunCancelled{};
		WriteInChunks(facts, cancel, [this, &repositoryId](std::vector<FileFacts>& piece) { stores.facts.Save(repositoryId, piece); return 0; });
	}

	// Headings become symbols, so symbol search, outlines and citations work on documents as they
	// are; the prose under them goes to the document search table.
	int IndexPipeline::IndexDocuments(const std::string& repositoryId, const std::filesystem::path& root,
		const std::vector<const ScannedFile*>& documents)
	{
		std::vector<FileSymbols> symbolBatches;
		std::vector<FileSections> sectionBatches;
		std::vector<FileStatusUpdate> statuses;
		std::string content;
		for (const ScannedFile* file : documents)
		{
			if (file->sizeBytes > settings.documentMaxBytes)
			{
				statuses.push_back({ file->id, ParseStatus::Skipped, "document larger than the document size limit" });
				symbolBatches.push_back({ file->id, {} });
				sectionBatches.push_back({ file->id, file->relPath, {} });
				continue;
			}
			if (!ReadWholeFile(root / FromUtf8(file->relPath), content))
			{
				statuses.push_back({ file->id, ParseStatus::Failed, "cannot read the file" });
				continue;
			}
			FileSections sections{ file->id, file->relPath, SplitDocument(content, file->relPath, file->language) };
			FileSymbols symbols{ file->id, {} };
			for (const DocumentSection& section : sections.sections)
			{
				const std::string qualifiedName = section.QualifiedName();
				symbols.symbols.push_back({ SymbolId(file->id, qualifiedName, "section", section.startLine), repositoryId, file->id,
					"section", section.heading, qualifiedName, section.startLine, section.endLine,
					file->relPath + "#" + qualifiedName, "", true });
			}
			symbolBatches.push_back(std::move(symbols));
			sectionBatches.push_back(std::move(sections));
			statuses.push_back({ file->id, ParseStatus::Ok, "" });
		}
		stores.symbols.ReplaceForFiles(symbolBatches);
		stores.files.SetStatuses(statuses);
		return stores.documents.ReplaceForFiles(repositoryId, sectionBatches);
	}

	int IndexPipeline::ResolveRepository(const std::string& repositoryId, const std::vector<ParsedFile>& parsed,
		const std::vector<const ScannedFile*>& codeFiles, const std::unordered_map<std::string, std::string>& fileIdByPath,
		const std::function<void()>& saving, const std::function<bool()>& cancelled, const std::function<void(int done, int total)>& linking,
		const std::function<void(int done, int total)>& writing, const std::unordered_map<std::string, std::string>* previousFacts,
		int* filesLinked)
	{
		const auto started = std::chrono::steady_clock::now();
		const auto seconds = [&started] { return (std::to_string(std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()).substr(0, 6)); };
		// Files parsed in this run are in memory; the others come back from their saved facts.
		std::unordered_set<std::string> parsedPaths;
		for (const ParsedFile& file : parsed)
			parsedPaths.insert(file.relPath);
		std::unordered_map<std::string, const ScannedFile*> codeById;
		for (const ScannedFile* file : codeFiles)
			if (parsedPaths.count(file->relPath) == 0)
				codeById.emplace(file->id, file);
		std::vector<ParsedFile> restored;
		restored.reserve(codeById.size());
		{
			// The facts are read in one go (no lock is held afterwards); decoding is per file, so it runs on the pool.
			std::vector<FileFacts> saved = stores.facts.ForRepository(repositoryId);
			std::vector<const ScannedFile*> fileOf(saved.size(), nullptr);
			for (std::size_t index = 0; index < saved.size(); ++index)
			{
				const auto file = codeById.find(saved[index].fileId);
				if (file != codeById.end())
					fileOf[index] = file->second;
			}
			std::vector<ParsedFile> decoded(saved.size());
			std::vector<char> decodedOk(saved.size(), 0);
			ParallelForOnHub(HubToUse(), saved.size(), WorkerCount() - 1, nullptr, [&](std::size_t index)
			{
				if (fileOf[index] == nullptr)
					return;
				decoded[index].relPath = fileOf[index]->relPath;
				decoded[index].language = fileOf[index]->language;
				decodedOk[index] = (DecodeFacts(saved[index].facts, decoded[index]) ? 1 : 0);
			}, "Decode facts");
			for (std::size_t index = 0; index < saved.size(); ++index)   // in the stored order, as before
			{
				if (fileOf[index] == nullptr)
					continue;
				if (decodedOk[index] != 0)
					restored.push_back(std::move(decoded[index]));
				else
					Log(LogLevel::Warning, "Saved facts of " + fileOf[index]->relPath + " are damaged; a full index run repairs them");
			}
		}
		std::vector<const ParsedFile*> all;
		all.reserve(parsed.size() + restored.size());
		for (const ParsedFile& file : parsed)
			all.push_back(&file);
		for (const ParsedFile& file : restored)
			all.push_back(&file);
		std::sort(all.begin(), all.end(), [](const ParsedFile* left, const ParsedFile* right) { return left->relPath < right->relPath; });

		Log(LogLevel::Info, "Linking: " + std::to_string(all.size()) + " files read back after " + seconds() + " s");
		if (filesLinked != nullptr)
			*filesLinked = static_cast<int>(all.size());
		if (previousFacts != nullptr)
		{
			// Only the files the change reaches: the same links as linking everything, or nothing if that cannot be shown.
			std::vector<ParsedFile> before;
			before.reserve(previousFacts->size());
			LinkChange change;
			bool readable = true;
			for (const ParsedFile& file : parsed)
			{
				const auto saved = previousFacts->find(fileIdByPath.at(file.relPath));
				ParsedFile old;
				old.relPath = file.relPath;
				old.language = file.language;
				if (saved == previousFacts->end() || !DecodeFacts(saved->second, old))
				{
					readable = false;
					break;
				}
				before.push_back(std::move(old));
				change.changed.insert(file.relPath);
			}
			if (readable)
			{
				for (const ParsedFile& old : before)
					change.before.emplace(old.relPath, &old);
				if (std::optional<PartialGraph> partial = Resolver::ResolveChanged(all, fileIdByPath, change, cancelled, linking))
				{
					std::unordered_set<std::string> fileIds;
					for (const std::string& path : partial->paths)
						fileIds.insert(fileIdByPath.at(path));
					Log(LogLevel::Info, "Linking: " + std::to_string(partial->paths.size()) + " of " + std::to_string(all.size()) +
						" files reached by the change, resolved after " + seconds() + " s; writing their links");
					if (saving)
						saving();
					if (!(cancelled && cancelled()) && !stores.graph.HasLinksFromOtherFiles(repositoryId, fileIds) &&
						stores.graph.SyncGraphFiles(repositoryId, fileIds, partial->graph.edges, partial->graph.references, Resolver::kVersion, cancelled))
					{
						if (filesLinked != nullptr)
							*filesLinked = static_cast<int>(partial->paths.size());
						if (writing)
							writing(static_cast<int>(fileIds.size()), static_cast<int>(fileIds.size()));
						const int total = stores.graph.EdgeCount(repositoryId);
						Log(LogLevel::Info, "Graph: " + std::to_string(total) + " edges, the links of " + std::to_string(fileIds.size()) + " files rewritten, after " + seconds() + " s");
						return total;
					}
					if (cancelled && cancelled())
						return 0;
					Log(LogLevel::Info, "Linking: the partial links could not be written alone; linking every file");
				}
			}
		}
		const ResolvedGraph graph = Resolver::Resolve(all, fileIdByPath, cancelled, linking);
		Log(LogLevel::Info, "Linking: calls resolved after " + seconds() + " s; writing the links");
		if (saving)
			saving();
		SyncCounts references;
		const SyncCounts edges = stores.graph.SyncGraph(repositoryId, graph.edges, graph.references, references, Resolver::kVersion, cancelled,
			writing);
		Log(LogLevel::Info, "Graph: " + std::to_string(edges.total) + " edges (" + std::to_string(edges.changed) + " rewritten), " +
			std::to_string(references.total) + " references (" + std::to_string(references.changed) + " rewritten), " +
			std::to_string(graph.unresolvedCalls) + " calls outside the repository, after " + seconds() + " s");
		return edges.total;
	}
}

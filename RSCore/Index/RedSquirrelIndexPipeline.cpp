#include "RedSquirrelIndexPipeline.h"

#include <algorithm>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

#include "RedSquirrelCppParser.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"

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

		bool NeedsParsing(const ScannedFile& file, const std::unordered_map<std::string, StoredFileState>& stored)
		{
			const auto found = stored.find(file.id);
			if (found == stored.end() || found->second.sha256 != file.sha256)
				return true;
			const ParseStatus status = found->second.parseStatus;
			return status == ParseStatus::Pending || status == ParseStatus::Failed;   // a run stopped half way
		}
	}

	IndexRun IndexPipeline::Run(const RepositoryRecord& repository, const IndexOptions& options,
		const IndexProgressCallback& progress, const std::atomic<bool>* cancel)
	{
		IndexRun run = runs.Start(repository.id, CppParser::kBackend);
		const auto report = [&](const char* stage, int done, int total)
		{
			if (progress)
				progress({ stage, done, total });
		};
		const auto checkCancel = [&]
		{
			if (cancel && cancel->load())
				throw RunCancelled{};
		};
		try
		{
			const std::filesystem::path root = FromUtf8(repository.rootPath);
			run.status = IndexStatus::Scanning;
			runs.Save(run);
			report("scanning", 0, 0);
			ScanResult scan = ScanRepository(repository.id, root, FileRules(settings), settings.maxFileBytes);
			if (options.maxFiles > 0 && static_cast<int>(scan.files.size()) > options.maxFiles)
				scan.files.resize(static_cast<std::size_t>(options.maxFiles));
			checkCancel();

			// Compare with what is stored before saving the scan, or every file would look unchanged.
			const std::unordered_map<std::string, StoredFileState> stored = files.StoredStates(repository.id);
			std::vector<const ScannedFile*> targets;
			std::unordered_set<std::string> presentIds;
			std::unordered_map<std::string, std::string> fileIdByPath;
			for (const ScannedFile& file : scan.files)
			{
				presentIds.insert(file.id);
				fileIdByPath[file.relPath] = file.id;
				if (CppParser::Supports(file.language) && (options.full || NeedsParsing(file, stored)))
					targets.push_back(&file);
			}
			files.Save(repository.id, scan.files);
			files.RemoveMissing(repository.id, presentIds);   // their symbols go with them
			run.filesTotal = static_cast<int>(scan.files.size());
			runs.Save(run);
			Log(LogLevel::Info, "Indexing " + repository.name + ": " + std::to_string(scan.files.size()) + " files, " +
				std::to_string(targets.size()) + " to parse");

			run.status = IndexStatus::Parsing;
			runs.Save(run);
			ParseOutcome outcome = ParseAll(root, targets, progress, cancel);
			checkCancel();
			run.filesParsed = static_cast<int>(outcome.parsed.size());
			run.filesFailed = outcome.failed;

			report("saving", 0, run.filesParsed);
			run.symbolsWritten = SaveSymbols(repository.id, outcome.parsed, fileIdByPath);
			files.SetStatuses(outcome.statuses);

			run.status = IndexStatus::Completed;
			run.finishedAt = NowUtc();
			runs.Save(run);
			report("completed", run.filesParsed, run.filesParsed);
		}
		catch (const RunCancelled&)
		{
			run.status = IndexStatus::Cancelled;
			run.finishedAt = NowUtc();
			runs.Save(run);
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Error, "Index run failed for " + repository.name + ": " + error.what());
			run.status = IndexStatus::Failed;
			run.error = error.what();
			run.finishedAt = NowUtc();
			runs.Save(run);
		}
		return run;
	}

	IndexPipeline::ParseOutcome IndexPipeline::ParseAll(const std::filesystem::path& root,
		const std::vector<const ScannedFile*>& targets, const IndexProgressCallback& progress,
		const std::atomic<bool>* cancel) const
	{
		const unsigned cores = (std::max)(1u, std::thread::hardware_concurrency());
		const std::size_t threadCount = (std::min)(targets.size(),
			static_cast<std::size_t>(settings.parseThreads > 0 ? static_cast<unsigned>(settings.parseThreads) : cores));
		std::vector<ParsedFile> parsedByTarget(targets.size());
		std::vector<FileStatusUpdate> statusByTarget(targets.size());
		std::atomic<std::size_t> next{ 0 };
		std::atomic<int> done{ 0 };
		std::mutex progressMutex;

		const auto work = [&]
		{
			CppParser parser;   // tree-sitter parsers are not shared between threads
			std::string content;
			for (std::size_t index = next++; index < targets.size(); index = next++)
			{
				if (cancel && cancel->load())
					return;
				const ScannedFile& file = *targets[index];
				if (!ReadWholeFile(root / FromUtf8(file.relPath), content))
					statusByTarget[index] = { file.id, ParseStatus::Failed, "cannot read the file" };
				else
				{
					parsedByTarget[index] = parser.Parse(file.relPath, content, file.language);
					const ParsedFile& parsed = parsedByTarget[index];
					statusByTarget[index] = { file.id, parsed.HasErrors() ? ParseStatus::Partial : ParseStatus::Ok,
						parsed.HasErrors() ? parsed.diagnostics.front().message : std::string() };
				}
				const int finished = ++done;
				if (progress && finished % 200 == 0)
				{
					std::lock_guard<std::mutex> lock(progressMutex);
					progress({ "parsing", finished, static_cast<int>(targets.size()) });
				}
			}
		};
		std::vector<std::jthread> workers;
		for (std::size_t worker = 1; worker < threadCount; ++worker)
			workers.emplace_back(work);
		if (threadCount > 0)
			work();
		workers.clear();   // joins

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
		const std::unordered_map<std::string, std::string>& fileIdByPath)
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
		return symbols.ReplaceForFiles(batches);
	}
}

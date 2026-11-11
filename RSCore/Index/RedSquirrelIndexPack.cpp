#include "RedSquirrelIndexPack.h"

#include <algorithm>
#include <set>
#include <sstream>
#include <system_error>
#include <vector>

#include "RedSquirrelAtlasWriter.h"
#include "RedSquirrelCppParser.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelHash.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelIndexVersion.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelResolver.h"
#include "RedSquirrelVersion.h"

namespace redsquirrel
{
	namespace
	{
		std::string GitLine(const std::filesystem::path& root, const std::vector<std::string>& arguments)
		{
			std::vector<std::string> full = { "-c", "core.pager=", "-c", "core.quotePath=false" };
			full.insert(full.end(), arguments.begin(), arguments.end());
			const ProcessResult run = RunProcess("git", full, root);
			if (!run.Succeeded())
				return std::string();
			std::string text = run.output;
			while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
				text.pop_back();
			return text;
		}

		std::set<std::string> Split(const std::string& text, char separator)
		{
			std::set<std::string> parts;
			std::stringstream stream(text);
			for (std::string part; std::getline(stream, part, separator);)
			{
				while (!part.empty() && (part.back() == '\r' || part.back() == ' '))
					part.pop_back();
				if (!part.empty())
					parts.insert(part);
			}
			return parts;
		}

		void Put(Connection& pack, const char* key, const std::string& value)
		{
			pack.Prepare("INSERT INTO pack_info(key, value) VALUES (?, ?)").Bind(1, key).Bind(2, value).Run();
		}

		int Number(const std::string& text)
		{
			try
			{
				return (text.empty() ? 0 : std::stoi(text));
			}
			catch (const std::exception&)
			{
				return 0;
			}
		}
	}

	std::string RepositoryIdentity(const std::filesystem::path& root)
	{
		const std::set<std::string> roots = Split(GitLine(root, { "rev-list", "--max-parents=0", "HEAD" }), '\n');
		std::string identity;
		for (const std::string& commit : roots)
			identity += (identity.empty() ? "" : ",") + commit;
		return identity;
	}

	std::string RemoteWithoutCredentials(const std::string& url)
	{
		std::string clean = url.substr(0, url.find('?'));
		const std::size_t scheme = clean.find("://");
		if (scheme != std::string::npos)
		{
			// Everything up to the last '@' is the user part, even when the password holds a '/'. A path with an '@'
			// loses a little of itself; that is safer than keeping a password.
			const std::size_t hostStart = scheme + 3;
			const std::size_t at = clean.rfind('@');
			if (at != std::string::npos && at >= hostStart)
				clean.erase(hostStart, at + 1 - hostStart);
			return clean;
		}
		// scp style, "user@host:path": the user goes as well.
		const std::size_t colon = clean.find(':');
		const std::size_t at = clean.rfind('@', colon);
		if (colon != std::string::npos && at != std::string::npos && at < colon)
			clean.erase(0, at + 1);
		return clean;
	}

	IndexPackExport ExportIndexPack(Database& database, const RepositoryRecord& repository, const std::filesystem::path& atlasWrittenFile,
		const std::filesystem::path& packFile, const std::atomic<bool>* cancel)
	{
		IndexPackExport result;
		const std::filesystem::path root = FromUtf8(repository.rootPath);
		IndexPackInfo& info = result.info;
		info.format = kIndexPackFormat;
		info.packVersion = kIndexPackVersion;
		info.indexSchema = kIndexSchema;
		info.parserVersion = CppParser::kVersion;
		info.resolverVersion = Resolver::kVersion;
		info.appVersion = kRedSquirrelVersion;
		info.repositoryIdentity = RepositoryIdentity(root);
		info.remote = RemoteWithoutCredentials(GitLine(root, { "config", "--get", "remote.origin.url" }));
		info.commit = GitLine(root, { "rev-parse", "HEAD" });
		info.branch = GitLine(root, { "rev-parse", "--abbrev-ref", "HEAD" });
		info.createdAt = NowUtc();
		if (info.repositoryIdentity.empty())
		{
			result.error = "A pack needs a git clone: its first commit tells another PC it has the same repository";
			return result;
		}
		info.uncommitted = static_cast<int>(GitWorkspace(root).Uncommitted().size());

		AtlasWrittenStore texts;
		std::error_code error;
		if (!atlasWrittenFile.empty() && std::filesystem::exists(atlasWrittenFile, error))
			texts.Load(atlasWrittenFile);
		info.atlasTexts = static_cast<int>(texts.Size());

		std::filesystem::create_directories(packFile.parent_path(), error);
		std::filesystem::path partial = packFile;
		partial += ".partial";
		std::filesystem::remove(partial, error);
		bool stopped = false;
		try
		{
			{
				// Everything that holds the file lives in this block: it is closed before the rename, and before the
				// catch below removes the partial file (Windows removes no open file).
				Connection pack(partial);
				pack.Execute("PRAGMA journal_mode=DELETE;"   // one file, no -wal beside it
					"CREATE TABLE pack_info (key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;"
					"CREATE TABLE pack_files (rel_path TEXT PRIMARY KEY, sha256 TEXT NOT NULL, parser_version TEXT NOT NULL,"
					" parse_status TEXT NOT NULL, facts TEXT NOT NULL) WITHOUT ROWID;"
					"CREATE TABLE pack_atlas (name TEXT PRIMARY KEY, json TEXT NOT NULL) WITHOUT ROWID;");
				Transaction transaction(pack);
				// Only facts of files that were parsed, by a parser whose results this build (and so the team's) accepts.
				Statement rows = database.ForThisThread().Prepare(
					"SELECT f.rel_path, f.sha256, f.parse_status, ff.parser_version, ff.facts FROM files f "
					"JOIN file_facts ff ON ff.file_id = f.id WHERE f.repo_id = ? AND f.parse_status IN ('ok', 'partial') "
					"ORDER BY f.rel_path");
				rows.Bind(1, repository.id);
				Statement insert = pack.Prepare(
					"INSERT OR REPLACE INTO pack_files(rel_path, sha256, parser_version, parse_status, facts) VALUES (?, ?, ?, ?, ?)");
				while (rows.Step())
				{
					if (cancel != nullptr && cancel->load())
					{
						stopped = true;
						break;
					}
					if (!ParserVersionAccepted(rows.Text(3)))
						continue;
					insert.Bind(1, rows.Text(0)).Bind(2, rows.Text(1)).Bind(3, rows.Text(3)).Bind(4, rows.Text(2)).Bind(5, rows.Text(4)).Run();
					insert.Reset();
					++info.files;
				}
				if (!texts.Empty())
					pack.Prepare("INSERT INTO pack_atlas(name, json) VALUES ('written', ?)").Bind(1, texts.ToJson().dump()).Run();
				Put(pack, "format", info.format);
				Put(pack, "pack_version", std::to_string(info.packVersion));
				Put(pack, "index_schema", std::to_string(info.indexSchema));
				Put(pack, "parser_version", info.parserVersion);
				Put(pack, "resolver_version", info.resolverVersion);
				Put(pack, "app_version", info.appVersion);
				Put(pack, "repository_identity", info.repositoryIdentity);
				Put(pack, "remote", info.remote);
				Put(pack, "commit", info.commit);
				Put(pack, "branch", info.branch);
				Put(pack, "created_at", info.createdAt);
				Put(pack, "files", std::to_string(info.files));
				Put(pack, "atlas_texts", std::to_string(info.atlasTexts));
				Put(pack, "uncommitted", std::to_string(info.uncommitted));
				if (!stopped)
					transaction.Commit();
			}   // closed before it is renamed (Windows renames no open file)
			if (stopped)
			{
				std::filesystem::remove(partial, error);
				result.error = "Stopped";
				return result;
			}
			if (info.files == 0)
			{
				std::filesystem::remove(partial, error);
				result.error = "The index of " + repository.name + " has no parsed files yet; update it first";
				return result;
			}
			std::filesystem::remove(packFile, error);
			std::filesystem::rename(partial, packFile, error);
			if (error)
			{
				result.error = "Could not write " + ToUtf8(packFile) + ": " + error.message();
				return result;
			}
		}
		catch (const std::exception& problem)
		{
			std::filesystem::remove(partial, error);
			result.error = std::string("Could not write the pack: ") + problem.what();
			return result;
		}
		info.sha256 = Sha256OfFile(packFile);
		result.ok = true;
		Log(LogLevel::Info, "Index pack of " + repository.name + ": " + DescribeIndexPack(info));
		return result;
	}

	IndexPackContents ReadIndexPack(const std::filesystem::path& packFile, bool withFacts)
	{
		IndexPackContents contents;
		std::error_code error;
		if (!std::filesystem::is_regular_file(packFile, error))
		{
			contents.error = "No pack at " + ToUtf8(packFile);
			return contents;
		}
		const std::uintmax_t bytes = std::filesystem::file_size(packFile, error);
		if (error || bytes > kMaxPackBytes)
		{
			contents.error = "The pack is larger than a pack may be (" + std::to_string(kMaxPackBytes >> 20) + " MB)";
			return contents;
		}
		try
		{
			Connection pack(packFile, true);
			std::unordered_map<std::string, std::string> values;
			Statement rows = pack.Prepare("SELECT key, value FROM pack_info LIMIT 100");
			while (rows.Step())
				values[rows.Text(0).substr(0, 64)] = rows.Text(1).substr(0, kMaxPackValueBytes);
			IndexPackInfo& info = contents.info;
			info.format = values["format"];
			info.packVersion = Number(values["pack_version"]);
			info.indexSchema = Number(values["index_schema"]);
			info.parserVersion = values["parser_version"];
			info.resolverVersion = values["resolver_version"];
			info.appVersion = values["app_version"];
			info.repositoryIdentity = values["repository_identity"];
			info.remote = values["remote"];
			info.commit = values["commit"];
			info.branch = values["branch"];
			info.createdAt = values["created_at"];
			info.files = Number(values["files"]);
			info.atlasTexts = Number(values["atlas_texts"]);
			info.uncommitted = Number(values["uncommitted"]);
			if (info.format != kIndexPackFormat)
			{
				contents.error = "Not a RedSquirrel index pack";
				return contents;
			}
			Statement count = pack.Prepare("SELECT COUNT(*) FROM pack_files");
			if (count.Step() && count.Int(0) > kMaxPackFiles)
			{
				contents.error = "The pack lists more files than a pack may (" + std::to_string(kMaxPackFiles) + ")";
				return contents;
			}
			Statement atlas = pack.Prepare("SELECT json FROM pack_atlas WHERE name = 'written' AND length(json) <= ?");
			atlas.Bind(1, static_cast<std::int64_t>(kMaxPackAtlasBytes));
			if (atlas.Step())
				contents.atlasJson = atlas.Text(0);
			if (withFacts)
			{
				// Rows too big for a file's facts are left out (their files are simply parsed).
				auto facts = std::make_shared<std::unordered_map<std::string, SharedFacts>>();
				Statement files = pack.Prepare("SELECT rel_path, sha256, parser_version, parse_status, facts FROM pack_files "
					"WHERE length(facts) <= ? AND length(rel_path) <= 1024 LIMIT ?");
				files.Bind(1, static_cast<std::int64_t>(kMaxPackFactsBytes)).Bind(2, kMaxPackFiles);
				while (files.Step())
					(*facts)[files.Text(0)] = { files.Text(1), files.Text(2), ParseStatusFrom(files.Text(3)), files.Text(4) };
				contents.facts = std::move(facts);
			}
			contents.info.sha256 = Sha256OfFile(packFile);
		}
		catch (const std::exception& problem)
		{
			contents.error = std::string("Cannot read the pack: ") + problem.what();
		}
		return contents;
	}

	std::string CheckIndexPack(const IndexPackInfo& info, const std::filesystem::path& root)
	{
		if (info.format != kIndexPackFormat)
			return "Not a RedSquirrel index pack";
		if (info.packVersion > kIndexPackVersion)
			return "The pack was made by a newer RedSquirrel (" + info.appVersion + "); update this one first";
		if (info.indexSchema < kIndexSchemaCompatibleSince || info.indexSchema > kIndexSchema)
			return "The pack's index schema (" + std::to_string(info.indexSchema) + ") does not fit this build's ("
				+ std::to_string(kIndexSchema) + ")";
		const std::string local = RepositoryIdentity(root);
		if (local.empty())
			return "This folder is no git clone, so it cannot be matched with the pack";
		const std::set<std::string> ours = Split(local, ',');
		const std::set<std::string> theirs = Split(info.repositoryIdentity, ',');
		const bool same = std::any_of(theirs.begin(), theirs.end(), [&ours](const std::string& commit) { return ours.count(commit) > 0; });
		if (!same)
			return "The pack is for another repository" + (info.remote.empty() ? std::string() : " (" + info.remote + ")");
		return std::string();
	}

	IndexPackImport PrepareIndexPackImport(const std::filesystem::path& packFile, const std::filesystem::path& root,
		const std::filesystem::path& atlasWrittenFile)
	{
		IndexPackImport result;
		IndexPackContents contents = ReadIndexPack(packFile, false);
		result.info = contents.info;   // with the file's hash, for the record of where the index came from
		if (contents.error.empty())
			contents.error = CheckIndexPack(contents.info, root);
		if (!contents.error.empty())
		{
			result.error = contents.error;
			return result;
		}
		contents = ReadIndexPack(packFile, true);   // the facts only once the pack is known to fit
		if (!contents.error.empty() || !contents.facts)
		{
			result.error = contents.error.empty() ? "The pack has no facts" : contents.error;
			return result;
		}
		if (!contents.atlasJson.empty() && !atlasWrittenFile.empty())
		{
			const Json parsed = Json::parse(contents.atlasJson, nullptr, false);
			if (parsed.is_object())
			{
				AtlasWrittenStore packTexts;
				packTexts.FromJson(parsed);
				AtlasWrittenStore local;
				std::error_code error;
				std::filesystem::create_directories(atlasWrittenFile.parent_path(), error);
				local.Load(atlasWrittenFile);
				const std::size_t before = local.Size();
				local.AddMissing(packTexts);   // the person's own texts stay; the pack fills the places they have none for
				result.atlasTextsAdded = static_cast<int>(local.Size() - before);
				if (result.atlasTextsAdded > 0 && !local.Save())
					Log(LogLevel::Warning, "The pack's Atlas texts could not be saved to " + ToUtf8(atlasWrittenFile));
			}
		}
		result.seed = std::move(contents.facts);
		result.ok = true;
		return result;
	}

	void RecordImportedPack(Database& database, const std::string& repositoryId, const IndexPackInfo& info)
	{
		const Json record = { { "sha256", info.sha256 }, { "commit", info.commit }, { "remote", info.remote }, { "app_version", info.appVersion },
			{ "imported_at", NowUtc() } };
		database.ForThisThread().Prepare("INSERT INTO index_info(key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value")
			.Bind(1, "pack:" + repositoryId).Bind(2, record.dump()).Run();
	}

	std::string DescribeIndexPack(const IndexPackInfo& info)
	{
		const std::string commit = info.commit.substr(0, 9);
		return (std::to_string(info.files) + " files at " + (commit.empty() ? std::string("an unknown commit") : commit)
			+ (info.branch.empty() || info.branch == "HEAD" ? std::string() : " (" + info.branch + ")")
			+ ", " + std::to_string(info.atlasTexts) + " Atlas texts, built " + info.createdAt.substr(0, 10)
			+ (info.appVersion.empty() ? std::string() : " by " + info.appVersion)
			+ (info.uncommitted > 0 ? "; " + std::to_string(info.uncommitted) + " files were uncommitted" : std::string())
			+ (info.sha256.empty() ? std::string() : "; SHA-256 " + info.sha256.substr(0, 12)));
	}
}

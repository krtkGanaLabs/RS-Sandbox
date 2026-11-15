#pragma once

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "RedSquirrelGraphStore.h"
#include "RedSquirrelParsedFile.h"

namespace redsquirrel
{
	struct ResolvedGraph
	{
		std::vector<GraphEdge> edges;
		std::vector<SymbolReference> references;
		int unresolvedCalls = 0;
		// Only set by a partial resolve: a link was made from a function of another file than the one it was found in (the
		// same qualified name is defined in several files), so one file's rows are no longer its own.
		bool foreignAttribution = false;
		bool wakeUps = false;   // a partial resolve met condition-variable calls, whose links join several files
	};

	// What changed since the stored links were made: the files parsed anew with their facts of the last run.
	struct LinkChange
	{
		std::unordered_map<std::string, const ParsedFile*> before;   // by path
		std::unordered_set<std::string> changed;                     // paths whose new facts are among the files given
		double maxShare = 0.25;                                      // more than this share of the files: not worth it
	};

	struct PartialGraph
	{
		ResolvedGraph graph;                      // the links of `paths` only
		std::unordered_set<std::string> paths;    // the files that were linked again
	};

	// Turns the written names of every parsed file into scored edges. A single-file parser cannot
	// know what a name means, so every edge carries a confidence and the rule that produced it.
	// Strongest evidence first:
	//   qualified_name   0.95  Base::Init(), ns::Helper()
	//   same_file        0.90  the only definition of that name in this file
	//   receiver_type    0.88  peer_->Update() where peer_'s written type owns Update
	//   receiver_class   0.85  Logger::Instance().Info()
	//   method_of_scope  0.80  an unqualified call inside a class that has the method
	//   namespace_scope  0.78  the name in an enclosing namespace, innermost first
	//   include_closure  0.70  the only definition among included files and their .cpp
	//   overload         0.60  one of a known class's overloads that fit the arguments, up to 3
	//   global_unique    0.55  the only definition in the repository
	//   ambiguous        0.25  several candidates; the first three are kept
	// Calls into the standard library or other outside code match nothing and are dropped.
	class Resolver
	{
	public:
		static constexpr const char* kVersion = "7";   // raise when the rules change; a full re-index picks them up
		// Stored graphs from this version on are kept; raise it only when older links would be wrong.
		static constexpr const char* kCompatibleVersion = "7";
		// fileIdByPath must hold every file in the repository, so includes find their target.
		// cancelled: asked between files; when it says yes the graph so far comes back and the caller drops it.
		// progress: told the files done and the total about every 100 files, so a long link shows it moves.
		static ResolvedGraph Resolve(const std::vector<const ParsedFile*>& files,
			const std::unordered_map<std::string, std::string>& fileIdByPath, const std::function<bool()>& cancelled = nullptr,
			const std::function<void(int done, int total)>& progress = nullptr);

		// The links of only the files whose result can differ from the stored ones after `change`: the changed files, the
		// files that include a changed file whose own includes changed, and the files that mention a name the changed
		// files added, removed or altered (a symbol, a member variable, a base class and its derived classes). Every other
		// file keeps its stored links. Empty when that cannot be told safely (condition-variable calls, links made across
		// files, too many files); the caller then links everything. The same files give the same links as Resolve.
		static std::optional<PartialGraph> ResolveChanged(const std::vector<const ParsedFile*>& files,
			const std::unordered_map<std::string, std::string>& fileIdByPath, const LinkChange& change,
			const std::function<bool()>& cancelled = nullptr, const std::function<void(int done, int total)>& progress = nullptr);

		// notify_one() or wait() on a receiver: these join the functions of several files.
		static bool HasWakeUpCalls(const ParsedFile& file);
	};
}

#pragma once

#include <string>
#include <vector>

#include "RedSquirrelFileRules.h"

namespace redsquirrel
{
	// What one parser run found in one file. Names are still unresolved: turning
	// them into edges needs the whole repository, which is the resolver's job.
	// An empty string means "none" throughout (no parent, outside any function).

	enum class SymbolKind { Class, Struct, Function, Method, Template, Concept, Macro, Module, Section, Field };
	const char* SymbolKindName(SymbolKind kind);   // as stored: "class", "struct", ...

	struct SourceSpan
	{
		int startLine = 0;   // 1-based, inclusive
		int startColumn = 0;
		int endLine = 0;     // 1-based, inclusive
		int endColumn = 0;
	};

	struct SymbolInfo
	{
		SymbolKind kind = SymbolKind::Function;
		std::string name;
		std::string qualifiedName;   // with the scopes it was written in, not a mangled name
		SourceSpan span;
		std::string signature;
		std::string parentQualifiedName;
		bool isDefinition = true;    // prototypes count too, so header-only names resolve; definitions win
	};

	struct IncludeInfo
	{
		std::string target;
		bool isSystem = false;
		int line = 0;
	};

	struct CallSite
	{
		std::string calleeName;
		std::string enclosingQualifiedName;
		int line = 0;
		std::string receiverHint;   // "peer_" in peer_->update(): narrows the class without type inference
		int argumentCount = -1;     // -1 is unknown and never rules out an overload
		std::string argumentNames;  // "batch,,n": each argument that is a plain variable, so its type can pick an overload
	};

	// The written type of a variable, so a call through it can be resolved later.
	struct VariableInfo
	{
		std::string name;
		std::string typeName;
		std::string scopeQualifiedName;
		bool isMember = false;
		int line = 0;
	};

	// Only type mentions; calls and inheritance become references when they are resolved.
	struct TypeReference
	{
		std::string name;
		std::string enclosingQualifiedName;
		int line = 0;
	};

	// A function named where it is not called: handed to a thread, a callback registration or a macro
	// such as CREATE_THREAD(WorkerThread). It runs later, so it counts as a hand-over, not a call.
	struct PassedFunction
	{
		std::string name;
		std::string enclosingQualifiedName;
		int line = 0;
	};

	// A data member read or written inside a function: "cmdTargetPos = target" or "status.homed".
	// receiverHint is empty for the function's own members; the resolver drops names that are no member.
	struct MemberUse
	{
		std::string name;
		std::string enclosingQualifiedName;
		int line = 0;
		std::string receiverHint;
		bool isWrite = false;
	};

	struct Inheritance
	{
		std::string derivedQualifiedName;
		std::string baseName;
		std::string access = "public";
		int line = 0;
	};

	struct ParseDiagnostic
	{
		int line = 0;
		std::string message;
	};

	struct ParsedFile
	{
		std::string relPath;
		Language language = Language::Unknown;
		std::string backend;
		std::string parserVersion;
		std::vector<SymbolInfo> symbols;
		std::vector<IncludeInfo> includes;
		std::vector<CallSite> callSites;
		std::vector<Inheritance> inherits;
		std::vector<VariableInfo> variables;
		std::vector<TypeReference> references;
		std::vector<PassedFunction> passedFunctions;
		std::vector<MemberUse> memberUses;
		std::vector<ParseDiagnostic> diagnostics;

		bool HasErrors() const { return !diagnostics.empty(); }
	};
}

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

#include "RedSquirrelCppParser.h"

using namespace redsquirrel;

namespace
{
	ParsedFile Parse(const std::string& source, const std::string& relPath = "test.cpp")
	{
		CppParser parser;
		return parser.Parse(relPath, source, Language::Cpp);
	}

	const SymbolInfo* Find(const ParsedFile& parsed, const std::string& qualifiedName)
	{
		const auto found = std::find_if(parsed.symbols.begin(), parsed.symbols.end(),
			[&](const SymbolInfo& symbol) { return symbol.qualifiedName == qualifiedName; });
		return found == parsed.symbols.end() ? nullptr : &*found;
	}
}

TEST(RedSquirrelCppParser, FindsClassesAndInheritance)
{
	const ParsedFile parsed = Parse(
		"namespace net {\n"
		"class Transport { public: virtual void send(int) = 0; };\n"
		"class SessionManager : public Transport { public: void reconnect(); Transport* peer_; };\n"
		"}\n", "core/session.h");
	ASSERT_NE(Find(parsed, "net::Transport"), nullptr);
	ASSERT_NE(Find(parsed, "net::SessionManager"), nullptr);
	EXPECT_EQ(Find(parsed, "net::Transport")->kind, SymbolKind::Class);
	EXPECT_EQ(Find(parsed, "net::SessionManager::reconnect")->isDefinition, false);
	ASSERT_EQ(parsed.inherits.size(), 1u);
	EXPECT_EQ(parsed.inherits[0].derivedQualifiedName, "net::SessionManager");
	EXPECT_EQ(parsed.inherits[0].baseName, "Transport");
	ASSERT_EQ(parsed.variables.size(), 1u);
	EXPECT_EQ(parsed.variables[0].typeName, "Transport");
	EXPECT_EQ(parsed.variables[0].scopeQualifiedName, "net::SessionManager");
	EXPECT_TRUE(parsed.variables[0].isMember);
}

TEST(RedSquirrelCppParser, FindsMethodsCallsAndIncludes)
{
	const ParsedFile parsed = Parse(
		"#include \"core/session.h\"\n"
		"#include <vector>\n"
		"namespace net {\n"
		"void SessionManager::reconnect() {\n"
		"    peer_->send(retry(1, 2));\n"
		"}\n"
		"}\n");
	const SymbolInfo* method = Find(parsed, "net::SessionManager::reconnect");
	ASSERT_NE(method, nullptr);
	EXPECT_EQ(method->kind, SymbolKind::Method);
	EXPECT_EQ(method->name, "reconnect");
	EXPECT_EQ(method->signature, "void SessionManager::reconnect()");
	ASSERT_EQ(parsed.callSites.size(), 2u);
	EXPECT_EQ(parsed.callSites[0].calleeName, "send");
	EXPECT_EQ(parsed.callSites[0].receiverHint, "peer_");
	EXPECT_EQ(parsed.callSites[0].enclosingQualifiedName, "net::SessionManager::reconnect");
	EXPECT_EQ(parsed.callSites[1].calleeName, "retry");
	EXPECT_EQ(parsed.callSites[1].argumentCount, 2);
	ASSERT_EQ(parsed.includes.size(), 2u);
	EXPECT_EQ(parsed.includes[0].target, "core/session.h");
	EXPECT_FALSE(parsed.includes[0].isSystem);
	EXPECT_TRUE(parsed.includes[1].isSystem);
}

TEST(RedSquirrelCppParser, FunctionsInANamespaceAreNotMethods)
{
	const ParsedFile parsed = Parse(
		"namespace minisched {\n"
		"class Scheduler {\n"
		"public:\n"
		"    void run();\n"
		"};\n"
		"Scheduler makeDefaultScheduler();\n"
		"int helper() { return 1; }\n"
		"}\n");
	ASSERT_NE(Find(parsed, "minisched::Scheduler::run"), nullptr);
	EXPECT_EQ(Find(parsed, "minisched::Scheduler::run")->kind, SymbolKind::Method);
	ASSERT_NE(Find(parsed, "minisched::makeDefaultScheduler"), nullptr);
	EXPECT_EQ(Find(parsed, "minisched::makeDefaultScheduler")->kind, SymbolKind::Function);
	ASSERT_NE(Find(parsed, "minisched::helper"), nullptr);
	EXPECT_EQ(Find(parsed, "minisched::helper")->kind, SymbolKind::Function);
}

TEST(RedSquirrelCppParser, FindsAFunctionWithAReferenceReturnType)
{
	const ParsedFile parsed = Parse("Logger& Logger::instance() { static Logger value; return value; }\n");
	const SymbolInfo* function = Find(parsed, "Logger::instance");
	ASSERT_NE(function, nullptr);
	EXPECT_EQ(function->span.startLine, 1);
	EXPECT_EQ(function->span.endLine, 1);
}

TEST(RedSquirrelCppParser, NamesHiddenBehindAMacroKeepTheirRealName)
{
	const ParsedFile parsed = Parse("static int IMGUI_CDECL ChildWindowComparer(const void* a, const void* b) { return 0; }\n");
	EXPECT_NE(Find(parsed, "ChildWindowComparer"), nullptr);
}

TEST(RedSquirrelCppParser, ABrokenFileDegradesInsteadOfFailing)
{
	const ParsedFile parsed = Parse("class Foo { void bar( ; };  #include <");
	EXPECT_TRUE(parsed.HasErrors());
	EXPECT_NE(parsed.diagnostics[0].message.find("unparsed region"), std::string::npos);
}

TEST(RedSquirrelCppParser, FindsModulesConceptsAndMacros)
{
	const ParsedFile parsed = Parse(
		"export module orbit.feature;\n"
		"#define ORBIT_ENABLED 1\n"
		"template <typename T>\n"
		"concept Runnable = requires(T value) { value.run(); };\n", "feature.ixx");
	const auto has = [&](SymbolKind kind, const std::string& name)
	{
		return std::any_of(parsed.symbols.begin(), parsed.symbols.end(),
			[&](const SymbolInfo& symbol) { return symbol.kind == kind && symbol.name == name; });
	};
	EXPECT_TRUE(has(SymbolKind::Module, "orbit.feature"));
	EXPECT_TRUE(has(SymbolKind::Macro, "ORBIT_ENABLED"));
	EXPECT_TRUE(has(SymbolKind::Concept, "Runnable"));
}

TEST(RedSquirrelCppParser, TypesAreCleanedToWhatCouldOwnMethods)
{
	const ParsedFile parsed = Parse(
		"void Run() {\n"
		"    const std::shared_ptr<motion::Axis>& axis = Make();\n"
		"    std::map<int, Axis> table;\n"
		"    int count = 0;\n"
		"}\n");
	ASSERT_EQ(parsed.variables.size(), 2u);
	EXPECT_EQ(parsed.variables[0].typeName, "motion::Axis");
	EXPECT_EQ(parsed.variables[0].scopeQualifiedName, "Run");
	EXPECT_EQ(parsed.variables[1].typeName, "std::map<int, Axis>");
}

TEST(RedSquirrelCppParser, ExportedNamespacesKeepTheirScope)
{
	const ParsedFile parsed = Parse(
		"export module motion;\n"
		"export namespace motion {\n"
		"    namespace detail { int Clamp(int value); }\n"
		"    void Home() { detail::Clamp(1); }\n"
		"}\n", "motion.ixx");
	EXPECT_NE(Find(parsed, "motion::Home"), nullptr);
	EXPECT_NE(Find(parsed, "motion::detail::Clamp"), nullptr);
	ASSERT_EQ(parsed.callSites.size(), 1u);
	EXPECT_EQ(parsed.callSites[0].enclosingQualifiedName, "motion::Home");
}

TEST(RedSquirrelCppParser, SignaturesKeepReferencesPointersAndConst)
{
	const ParsedFile parsed = Parse(
		"class Logger {\n"
		"public:\n"
		"    static Logger& instance();\n"
		"    const char* Name() const;\n"
		"    void Write(const std::string& text,\n"
		"               int* count) noexcept;\n"
		"};\n"
		"Logger& Logger::instance() { static Logger one; return one; }\n");
	const auto signatureOf = [&parsed](const std::string& qualifiedName, bool definition)
	{
		for (const SymbolInfo& symbol : parsed.symbols)
			if (symbol.qualifiedName == qualifiedName && symbol.isDefinition == definition)
				return symbol.signature;
		return std::string("(none)");
	};
	EXPECT_EQ(signatureOf("Logger::instance", false), "Logger& instance()");
	EXPECT_EQ(signatureOf("Logger::instance", true), "Logger& Logger::instance()");
	EXPECT_EQ(signatureOf("Logger::Name", false), "const char* Name() const");
	EXPECT_EQ(signatureOf("Logger::Write", false), "void Write(const std::string& text, int* count) noexcept");
}

TEST(RedSquirrelCppParser, UnwrapsADeprecatedDeclarationAndKeepsWhatFollows)
{
	// The shape of llama.h: one wrapped declaration used to lose itself and every declaration after it.
	const ParsedFile parsed = Parse(
		"#define DEPRECATED(func, hint) func __attribute__((deprecated(hint)))\n"
		"extern \"C\" {\n"
		"    API int api_before(struct ctx * c);\n"
		"    DEPRECATED(API struct model * api_old(\n"
		"                   const char * path,\n"
		"                   struct params p),\n"
		"            \"use api_new, instead\");\n"
		"    API int api_decode(struct ctx * c, struct batch b);\n"
		"}\n", "api.h");
	const SymbolInfo* old = Find(parsed, "api_old");
	ASSERT_NE(old, nullptr);
	EXPECT_EQ(old->span.startLine, 4);
	const SymbolInfo* decode = Find(parsed, "api_decode");
	ASSERT_NE(decode, nullptr);
	EXPECT_EQ(decode->span.startLine, 8);
	EXPECT_NE(Find(parsed, "api_before"), nullptr);
}

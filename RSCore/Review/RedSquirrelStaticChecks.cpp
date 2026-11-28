#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelBaseline.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <deque>
#include <regex>
#include <set>
#include <sstream>
#include <cstring>
#include <cctype>

#include <tree_sitter/api.h>

#include "RedSquirrelFileRules.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelVersion.h"
#include "nlohmann/json.hpp"

extern "C" const TSLanguage* tree_sitter_cpp();

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;
		namespace fs = std::filesystem;

		// The limits of the checks that have one; the defaults are what the engine always used, a rules file changes them.
		struct Limits
		{
			int longFunction = 80;      // lines
			int deepNesting = 4;        // blocks inside blocks
			int manyParameters = 6;
			int complexity = 15;        // decision points + 1
			int largeFile = 1500;       // lines
			int testAssertions = 12;    // assertions in one gtest test
		};

		// A naming rule ready to run.
		struct NamingRule
		{
			std::string id;
			std::string title;
			std::string symbol;
			std::string message;
			std::string pattern;
			std::shared_ptr<const std::regex> expression;
		};

		std::string Type(TSNode node) { return ts_node_is_null(node) ? std::string() : ts_node_type(node); }
		int Line(TSNode node) { return static_cast<int>(ts_node_start_point(node).row) + 1; }
		int EndLine(TSNode node) { return static_cast<int>(ts_node_end_point(node).row) + 1; }

		// Each pattern is compiled once for the whole process; null for one that does not compile. Bounded, so a long session
		// with many edited rules does not grow it without end.
		std::shared_ptr<const std::regex> CompiledRegex(const std::string& pattern)
		{
			static std::mutex mutex;
			static std::map<std::string, std::shared_ptr<const std::regex>> cache;
			std::lock_guard<std::mutex> lock(mutex);
			const auto found = cache.find(pattern);
			if (found != cache.end())
				return found->second;
			if (cache.size() >= 256)
				cache.clear();
			std::shared_ptr<const std::regex> compiled;
			try
			{
				compiled = std::make_shared<const std::regex>(pattern);
			}
			catch (const std::regex_error&)
			{
			}
			cache[pattern] = compiled;
			return compiled;
		}

		// std::regex recurses on long input; a failure counts as "no match", never as a crash.
		bool NameMatches(const std::string& name, const std::regex& expression)
		{
			try
			{
				if (name.size() > 2000)
					return true;   // not a name anyone wrote: no finding
				return std::regex_match(name, expression);
			}
			catch (const std::regex_error&)
			{
				return true;
			}
		}

		bool SearchMatches(const std::string& text, const std::regex& expression)
		{
			try
			{
				if (text.size() > 2000)
					return std::regex_search(text.substr(0, 2000), expression);   // std::regex recurses per character
				return std::regex_search(text, expression);
			}
			catch (const std::regex_error&)
			{
				return false;
			}
		}

		constexpr std::size_t kLongestPatternLine = 2000;   // minified files have lines no regex should be tried on

		// A banned-api rule ready to run.
		struct BannedRule
		{
			const Rule* rule = nullptr;
			bool anyUse = false;   // "identifier": every use of the name, not only calls
			bool members = false;  // also obj.name() and ptr->name(): another class's member of the same name
		};

		// A name as written, without spaces, template arguments or a leading "::"; "->" becomes ".".
		std::string NormalizedName(const std::string& text)
		{
			std::string out;
			int depth = 0;
			for (std::size_t index = 0; index < text.size(); ++index)
			{
				const char letter = text[index];
				if (letter == '-' && index + 1 < text.size() && text[index + 1] == '>')
				{
					if (depth == 0)
						out += '.';
					++index;
				}
				else if (letter == '<')
					++depth;
				else if (letter == '>')
					depth = depth > 0 ? depth - 1 : 0;
				else if (depth == 0 && !std::isspace(static_cast<unsigned char>(letter)))
					out += letter;
			}
			if (out.rfind("::", 0) == 0)
				out.erase(0, 2);
			return out;
		}

		// "strcpy" is banned as std::strcpy too, and as obj.strcpy only with members; "std::auto_ptr" only with its namespace.
		bool BannedNameIs(const std::string& used, const std::string& bannedName, bool members)
		{
			const std::string wanted = NormalizedName(bannedName);
			if (wanted.empty())
				return false;
			if (used == wanted)
				return true;
			if (wanted.find("::") == std::string::npos)
			{
				const std::size_t scope = used.rfind("::");
				const std::size_t member = used.rfind('.');
				std::size_t cut = std::string::npos;
				if (scope != std::string::npos)
					cut = scope + 2;
				if (member != std::string::npos && (cut == std::string::npos || member + 1 > cut))
				{
					if (!members)
						return false;   // a member of some object: its own function of that name, not the banned one
					cut = member + 1;
				}
				return (cut != std::string::npos && used.compare(cut, std::string::npos, wanted) == 0);
			}
			const std::string tail = "::" + wanted;
			return (used.size() > tail.size() && used.compare(used.size() - tail.size(), tail.size(), tail) == 0);
		}

		struct IncludeLine
		{
			std::string text;   // as written: <vector> or "Foo.h"
			int line = 0;
			uint32_t block = 0; // 0: not inside #if; else the start of the innermost #if, #ifdef, #elif or #else branch
		};

		bool IsConditionalBranch(const std::string& type)
		{
			return (type == "preproc_if" || type == "preproc_ifdef" || type == "preproc_elif" || type == "preproc_elifdef" || type == "preproc_else");
		}

		// Every #include, also those inside #if blocks and in code the parser could not read.
		void CollectIncludes(TSNode node, const std::string& source, std::vector<IncludeLine>& includes, int depth, uint32_t block = 0)
		{
			if (ts_node_is_null(node) || depth > 400)
				return;
			if (IsConditionalBranch(Type(node)))
				block = ts_node_start_byte(node) + 1;
			if (Type(node) == "preproc_include")
			{
				const TSNode path = ts_node_child_by_field_name(node, "path", 4);
				if (!ts_node_is_null(path))
				{
					const uint32_t start = ts_node_start_byte(path);
					const uint32_t end = ts_node_end_byte(path);
					if (end > start && end <= source.size())
						includes.push_back({ source.substr(start, end - start), Line(node), block });
				}
				return;
			}
			for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index)
				CollectIncludes(ts_node_named_child(node, index), source, includes, depth + 1, block);
		}

		bool PatternFinds(const std::string& pattern, const std::string& text)
		{
			const std::shared_ptr<const std::regex> expression = CompiledRegex(pattern);
			return (expression && SearchMatches(text, *expression));
		}

		void CheckIncludes(const Rule& rule, const std::vector<IncludeLine>& includes, const std::string& relPath, std::vector<StaticFinding>& findings)
		{
			const auto add = [&](int line, const std::string& text)
			{
				findings.push_back({ rule.id, relPath, line, line, "", rule.message.empty() ? text : rule.message, std::string() });
			};
			for (const IncludeLine& include : includes)
				for (const std::string& pattern : rule.forbidden)
					if (PatternFinds(pattern, include.text))
					{
						add(include.line, "#include " + include.text + " is not allowed here (" + rule.title + ").");
						break;
					}
			// Only an include outside #if counts as there: one in a branch may not be compiled.
			for (const std::string& pattern : rule.required)
				if (std::none_of(includes.begin(), includes.end(), [&](const IncludeLine& include) { return include.block == 0 && PatternFinds(pattern, include.text); }))
					add(1, "The file does not include " + pattern + " outside #if (" + rule.title + ").");
			if (rule.order.empty())
				return;
			// Each include's group is the first that matches; one in a group before the highest seen so far is out of order.
			// Each #if, #elif and #else branch is ordered on its own, the includes outside #if together.
			std::map<uint32_t, std::pair<int, std::string>> highestOf;   // by block: the highest group so far and its include
			for (const IncludeLine& include : includes)
			{
				auto found = highestOf.find(include.block);
				if (found == highestOf.end())
					found = highestOf.emplace(include.block, std::make_pair(-1, std::string())).first;
				int& highest = found->second.first;
				std::string& highestText = found->second.second;
				int group = -1;
				for (std::size_t index = 0; index < rule.order.size() && group < 0; ++index)
					if (PatternFinds(rule.order[index], include.text))
						group = static_cast<int>(index);
				if (group < 0)
					continue;
				if (group < highest)
					add(include.line, "#include " + include.text + " (group " + std::to_string(group + 1) + ") comes after " + highestText + " (group " +
						std::to_string(highest + 1) + "); " + rule.title + ".");
				else
				{
					highest = group;
					highestText = include.text;
				}
			}
		}

		void CheckFileHeader(const Rule& rule, const std::string& source, const std::string& relPath, std::vector<StaticFinding>& findings)
		{
			const int wanted = rule.limit > 0 ? rule.limit : 10;
			std::size_t end = 0;
			for (int line = 0; line < wanted && end < source.size(); ++line)
			{
				const std::size_t next = source.find('\n', end);
				end = next == std::string::npos ? source.size() : next + 1;
			}
			const std::string head = source.substr(0, (std::min)(end, static_cast<std::size_t>(2000)));   // std::regex recurses per character
			const std::shared_ptr<const std::regex> expression = CompiledRegex(rule.pattern);
			if (!expression)
				return;
			try
			{
				if (std::regex_search(head, *expression))
					return;
			}
			catch (const std::regex_error&)
			{
				return;   // too complex for this text: no finding rather than a wrong one
			}
			findings.push_back({ rule.id, relPath, 1, 1, "", rule.message.empty() ? ("The first " + std::to_string(wanted) +
				" lines do not have the file header of \"" + rule.title + "\".") : rule.message, std::string() });
		}

		struct Walker
		{
			const std::string& source;
			const std::string& path;
			const std::set<std::string>& on;
			std::vector<StaticFinding>& out;
			bool header = false;
			Limits limits;
			std::vector<NamingRule> naming;
			std::vector<BannedRule> banned;
			std::set<std::pair<std::string, int>> bannedAt;   // rule and line already reported: a qualified name is one finding
			std::set<std::string> members;                    // data members declared in this file (thread-unlocked-member)
			std::map<std::string, TSNode> functions;          // function bodies defined in this file, by name (thread-unlocked-member)
			std::set<uint32_t> forInitializers;               // start bytes of the declarations in for-headers (my-descriptive-names)
			std::set<int> threadLines;                        // lines whose thread start was already examined

			std::string Text(TSNode node) const
			{
				if (ts_node_is_null(node))
					return std::string();   // a field the parser could not fill in broken code
				const uint32_t start = ts_node_start_byte(node);
				const uint32_t end = ts_node_end_byte(node);
				return end > start && end <= source.size() ? source.substr(start, end - start) : std::string();
			}
			bool On(const char* id) const { return on.count(id) != 0; }
			void Add(const char* id, TSNode node, const std::string& symbol, const std::string& message)
			{
				if (On(id))
					out.push_back({ id, path, Line(node), EndLine(node), symbol, message });
			}

			static TSNode Field(TSNode node, const char* name) { return ts_node_child_by_field_name(node, name, static_cast<uint32_t>(std::strlen(name))); }

			std::string FunctionName(TSNode function) const
			{
				TSNode declarator = Field(function, "declarator");
				while (!ts_node_is_null(declarator) && Type(declarator) != "function_declarator")
				{
					TSNode inner = Field(declarator, "declarator");
					if (ts_node_is_null(inner))
						break;
					declarator = inner;
				}
				if (Type(declarator) == "function_declarator")
				{
					const TSNode name = Field(declarator, "declarator");
					if (!ts_node_is_null(name))
						return Text(name);
				}
				return "(function)";
			}

			int Parameters(TSNode function) const
			{
				TSNode declarator = Field(function, "declarator");
				while (!ts_node_is_null(declarator) && Type(declarator) != "function_declarator")
					declarator = Field(declarator, "declarator");
				if (ts_node_is_null(declarator))
					return 0;
				const TSNode list = Field(declarator, "parameters");
				int count = 0;
				for (uint32_t index = 0; !ts_node_is_null(list) && index < ts_node_named_child_count(list); ++index)
				{
					const std::string type = Type(ts_node_named_child(list, index));
					count += type.find("parameter_declaration") != std::string::npos ? 1 : 0;
				}
				return count;
			}

			static bool IsBlock(const std::string& type)
			{
				return type == "if_statement" || type == "for_statement" || type == "for_range_loop" || type == "while_statement" || type == "do_statement"
					|| type == "switch_statement" || type == "try_statement";
			}

			// Inside one function: complexity, the deepest nesting and its line.
			void Measure(TSNode node, int depth, int& complexity, int& deepest, TSNode& deepestAt)
			{
				const std::string type = Type(node);
				int here = depth;
				if (IsBlock(type))
				{
					here = depth + 1;
					if (here > deepest)
					{
						deepest = here;
						deepestAt = node;
					}
				}
				if (type == "if_statement" || type == "for_statement" || type == "for_range_loop" || type == "while_statement" || type == "do_statement"
					|| type == "catch_clause" || type == "conditional_expression")
					++complexity;
				else if (type == "case_statement" && Text(node).rfind("default", 0) != 0)
					++complexity;
				else if (type == "binary_expression")
				{
					const std::string op = Type(Field(node, "operator"));
					if (op == "&&" || op == "||" || op == "and" || op == "or")
						++complexity;
				}
				if (type == "lambda_expression")
					return;   // a lambda is measured on its own terms, not as part of the function around it
				for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index)
					Measure(ts_node_named_child(node, index), here, complexity, deepest, deepestAt);
			}

			void Function(TSNode node, const std::string& name)
			{
				const int lines = EndLine(node) - Line(node) + 1;
				if (lines > limits.longFunction)
					Add("long-function", node, name, name + " is " + std::to_string(lines) + " lines long (limit " + std::to_string(limits.longFunction) + ").");
				const int parameters = Parameters(node);
				if (parameters > limits.manyParameters)
					Add("many-parameters", node, name, name + " takes " + std::to_string(parameters) + " parameters (limit " + std::to_string(limits.manyParameters) + ").");
				const TSNode body = Field(node, "body");
				if (ts_node_is_null(body))
					return;
				int complexity = 1;
				int deepest = 0;
				TSNode deepestAt = body;
				Measure(body, 0, complexity, deepest, deepestAt);
				if (complexity > limits.complexity)
					Add("complexity", node, name, name + " has a complexity of " + std::to_string(complexity) + " (limit " + std::to_string(limits.complexity) + ").");
				if (deepest > limits.deepNesting)
				{
					StaticFinding finding{ "deep-nesting", path, Line(deepestAt), EndLine(deepestAt), name,
						name + " nests " + std::to_string(deepest) + " blocks deep here (limit " + std::to_string(limits.deepNesting) + ")." };
					if (On("deep-nesting"))
						out.push_back(finding);
				}
			}

			// Names the team has rules for: functions, types, enums, namespaces and data members.
			void CheckNaming(TSNode node, const std::string& type, const std::string& symbol)
			{
				std::string kind;
				std::string name;
				if (type == "function_definition")
				{
					kind = "function";
					name = FunctionName(node);
					const std::size_t scope = name.rfind("::");
					if (scope != std::string::npos)
						name = name.substr(scope + 2);
					if (name.empty() || name[0] == '~' || name.rfind("operator", 0) == 0 || name.find_first_of("<(") != std::string::npos)
						return;   // destructors, operators and what the parser could not name
				}
				else if (type == "class_specifier" || type == "struct_specifier" || type == "enum_specifier" || type == "namespace_definition")
				{
					kind = (type == "class_specifier" ? "class" : type == "struct_specifier" ? "struct" : type == "enum_specifier" ? "enum" : "namespace");
					if (ts_node_is_null(Field(node, "body")))
						return;   // a forward declaration or an elaborated type, not a definition
					name = Text(Field(node, "name"));
				}
				else if (type == "field_declaration")
				{
					TSNode declarator = Field(node, "declarator");
					while (!ts_node_is_null(declarator) && Type(declarator) != "field_identifier")
					{
						if (Type(declarator) == "function_declarator")
							return;   // a method declaration
						declarator = Field(declarator, "declarator");
					}
					if (ts_node_is_null(declarator))
						return;
					kind = "member";
					name = Text(declarator);
				}
				else
					return;
				if (name.empty())
					return;
				for (const NamingRule& rule : naming)
					if (rule.symbol == kind && On(rule.id.c_str()) && !NameMatches(name, *rule.expression))
						out.push_back({ rule.id, path, Line(node), EndLine(node), symbol, rule.message.empty() ?
							("The " + kind + " name \"" + name + "\" does not match the naming rule \"" + rule.title + "\" (" + rule.pattern + ").") : rule.message, std::string() });
			}

			// Calls (and with "identifier" every use) of the names a banned-api rule lists.
			void CheckBanned(TSNode node, const std::string& type, const std::string& symbol)
			{
				std::string used;
				const bool call = type == "call_expression";
				if (call)
					used = NormalizedName(Text(Field(node, "function")));
				else if (type == "identifier" || type == "type_identifier" || type == "qualified_identifier")
					used = NormalizedName(Text(node));
				else if (type == "field_identifier")
					used = "." + NormalizedName(Text(node));   // a member: only rules with members find it
				if (used.empty() || used.size() > 300)
					return;
				for (const BannedRule& entry : banned)
				{
					if (!call && !entry.anyUse)
						continue;
					for (const std::string& name : entry.rule->names)
						if (BannedNameIs(used, name, entry.members) && bannedAt.insert({ entry.rule->id, Line(node) }).second)
						{
							const Rule& rule = *entry.rule;
							std::string message = rule.message.empty() ? (NormalizedName(name) + " is not to be used here (" + rule.title + ").") : rule.message;
							if (!rule.replacement.empty())
								message += " Instead: " + rule.replacement;
							out.push_back({ rule.id, path, Line(node), EndLine(node), symbol, message, std::string() });
							break;
						}
				}
			}

			// ---- GoogleTest: TEST, TEST_F, TEST_P (tree-sitter reads TEST(Suite, Name) { ... } as a function named TEST) ----
			int testDepth = 0;   // inside a test body

			static bool IsTestMacro(const std::string& name)
			{
				return (name == "TEST" || name == "TEST_F" || name == "TEST_P" || name == "TYPED_TEST" || name == "TYPED_TEST_P");
			}

			// The two names a test macro takes, "Suite" and "Name"; false when the definition is not one.
			bool TestNames(TSNode function, std::string& suite, std::string& name) const
			{
				TSNode declarator = Field(function, "declarator");
				while (!ts_node_is_null(declarator) && Type(declarator) != "function_declarator")
					declarator = Field(declarator, "declarator");
				if (ts_node_is_null(declarator) || !IsTestMacro(Text(Field(declarator, "declarator"))))
					return false;
				const TSNode list = Field(declarator, "parameters");
				if (ts_node_is_null(list) || ts_node_named_child_count(list) != 2)
					return false;
				suite = Text(ts_node_named_child(list, 0));
				name = Text(ts_node_named_child(list, 1));
				const auto trim = [](std::string& text)
				{
					const std::size_t first = text.find_first_not_of(" \t\r\n");
					const std::size_t last = text.find_last_not_of(" \t\r\n");
					text = (first == std::string::npos ? std::string() : text.substr(first, last - first + 1));
				};
				trim(suite);
				trim(name);
				return (!suite.empty() && !name.empty());
			}

			static bool IsAssertionName(const std::string& id)
			{
				if (id.rfind("EXPECT_", 0) == 0 || id.rfind("ASSERT_", 0) == 0 || id.rfind("GTEST_", 0) == 0)
					return true;
				if (id == "FAIL" || id == "ADD_FAILURE" || id == "ADD_FAILURE_AT" || id == "SUCCEED")
					return true;
				// A helper written for the test: ExpectNear(...), AssertAxis(...), VerifyMove(...), CheckResult(...).
				for (const char* prefix : { "Expect", "Assert", "Verify", "Require", "Validate", "Check" })
					if (id.rfind(prefix, 0) == 0)
						return true;
				return false;
			}

			// Counts the assertions (identifiers) of a body; also sees into what the parser could not read.
			void CountAssertions(TSNode node, int& count, int depth) const
			{
				if (ts_node_is_null(node) || depth > 400)
					return;
				if (Type(node) == "identifier")
				{
					if (IsAssertionName(Text(node)))
						++count;
					return;
				}
				for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index)
					CountAssertions(ts_node_named_child(node, index), count, depth + 1);
			}

			static std::string LowerNoDigits(const std::string& name)
			{
				std::string out;
				for (const char letter : name)
					if (letter != '_' && !std::isdigit(static_cast<unsigned char>(letter)))
						out += static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
				return out;
			}

			static bool VagueTestName(const std::string& name)
			{
				static const std::set<std::string> vague = { "", "test", "tests", "case", "works", "work", "basic", "simple", "sample", "example", "sanity", "ok", "foo",
					"bar", "baz", "temp", "tmp", "misc", "run", "stuff", "new", "mytest", "testcase", "testone", "testtwo", "firsttest", "secondtest", "dummy", "something" };
				return (vague.count(LowerNoDigits(name)) != 0);
			}

			void CheckTest(TSNode function, const std::string& suite, const std::string& name)
			{
				const std::string symbol = suite + "." + name;
				if (name.rfind("DISABLED_", 0) == 0 || suite.rfind("DISABLED_", 0) == 0)
					Add("test-disabled", function, symbol, symbol + " is disabled: its coverage item is not covered and nothing says so.");
				if (VagueTestName(name))
					Add("test-name-vague", function, symbol, "The test name \"" + name + "\" does not say what it covers: name the unit, the situation and the expected result.");
				const TSNode body = Field(function, "body");
				if (ts_node_is_null(body))
					return;
				int assertions = 0;
				CountAssertions(body, assertions, 0);
				if (assertions == 0)
					Add("test-no-assertion", function, symbol, symbol + " has no EXPECT_ or ASSERT_: it runs code but does not check a result.");
				else if (assertions > limits.testAssertions)
					Add("test-many-assertions", function, symbol, symbol + " has " + std::to_string(assertions) + " assertions (limit " + std::to_string(limits.testAssertions) +
						"): split it by equivalence class or rule.");
			}

			// Inside a test: the arguments of EXPECT_/ASSERT_ macros, sleeps.
			void CheckTestCall(TSNode call, const std::string& symbol)
			{
				const std::string function = Text(Field(call, "function"));
				const bool equal = (function == "EXPECT_EQ" || function == "ASSERT_EQ");
				const bool unequal = (function == "EXPECT_NE" || function == "ASSERT_NE");
				const bool isTrue = (function == "EXPECT_TRUE" || function == "ASSERT_TRUE");
				const bool isFalse = (function == "EXPECT_FALSE" || function == "ASSERT_FALSE");
				if (testDepth > 0)
				{
					const std::size_t scope = function.find_last_of(":.");
					const std::string last = (scope == std::string::npos ? function : function.substr(scope + 1));
					if (last == "sleep_for" || last == "sleep_until" || last == "Sleep" || last == "usleep" || last == "sleep" || last == "SleepEx")
						Add("test-sleep", call, symbol, "A fixed sleep (" + last + ") makes the test depend on timing: wait for the event or a condition instead.");
				}
				if (!equal && !unequal && !isTrue && !isFalse)
					return;
				const TSNode arguments = Field(call, "arguments");
				std::vector<std::string> texts;
				std::vector<TSNode> nodes;
				for (uint32_t index = 0; !ts_node_is_null(arguments) && index < ts_node_named_child_count(arguments); ++index)
				{
					const TSNode argument = ts_node_named_child(arguments, index);
					if (Type(argument) == "comment")
						continue;
					nodes.push_back(argument);
					std::string text = Text(argument);
					text.erase(std::remove_if(text.begin(), text.end(), [](unsigned char letter) { return std::isspace(letter) != 0; }), text.end());
					texts.push_back(text);
				}
				if ((isTrue && texts.size() == 1 && texts[0] == "true") || (isFalse && texts.size() == 1 && texts[0] == "false"))
					Add("test-constant-assertion", call, symbol, function + "(" + texts[0] + ") cannot fail: it covers nothing.");
				else if ((equal || unequal) && texts.size() >= 2 && texts[0] == texts[1] && !texts[0].empty())
					Add("test-constant-assertion", call, symbol, function + " compares " + texts[0] + " with itself: it " + (equal ? "cannot fail." : "cannot pass."));
				if (equal || unequal)
					for (const TSNode& argument : nodes)
					{
						const std::string text = Text(argument);
						if (Type(argument) == "number_literal" && text.find('.') != std::string::npos && text.find("0x") == std::string::npos)
						{
							Add("test-float-expect-eq", call, symbol, function + " with " + text + ": use EXPECT_DOUBLE_EQ or EXPECT_NEAR, rounding breaks exact equality.");
							break;
						}
					}
			}

			// ---- Built-in Team rules (naming-*, thread-*) and My style rules (my-*) ----
			static bool IsPascal(const std::string& name)
			{
				return !name.empty() && std::isupper(static_cast<unsigned char>(name[0])) != 0
					&& std::all_of(name.begin(), name.end(), [](unsigned char letter) { return std::isalnum(letter) != 0; });
			}
			static bool IsCamel(const std::string& name)
			{
				return !name.empty() && std::islower(static_cast<unsigned char>(name[0])) != 0
					&& std::all_of(name.begin(), name.end(), [](unsigned char letter) { return std::isalnum(letter) != 0; });
			}
			static bool IsPlain(const std::string& name)
			{
				return !name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char letter) { return std::isalnum(letter) != 0 || letter == '_'; });
			}
			static bool IsConstantName(const std::string& name)
			{
				return std::none_of(name.begin(), name.end(), [](unsigned char letter) { return std::islower(letter) != 0; });
			}

			// The identifier a declarator declares: through pointers, references, arrays, initializers and function declarators.
			std::string DeclaredName(TSNode declarator) const
			{
				for (int guard = 0; guard < 8 && !ts_node_is_null(declarator); ++guard)
				{
					const std::string type = Type(declarator);
					if (type == "identifier" || type == "field_identifier")
						return Text(declarator);
					TSNode inner = Field(declarator, "declarator");
					if (ts_node_is_null(inner))
					{
						const uint32_t count = ts_node_named_child_count(declarator);
						if (count == 0)
							return std::string();
						inner = ts_node_named_child(declarator, count - 1);
					}
					declarator = inner;
				}
				return std::string();
			}

			// The function_declarator of a declarator chain (a method declaration), or a null node.
			TSNode FunctionDeclarator(TSNode declarator) const
			{
				for (int guard = 0; guard < 8 && !ts_node_is_null(declarator); ++guard)
				{
					if (Type(declarator) == "function_declarator")
						return declarator;
					declarator = Field(declarator, "declarator");
				}
				return TSNode{};
			}

			bool IsThreadType(TSNode node) const
			{
				const std::string type = Text(Field(node, "type"));
				return type == "std::thread" || type == "thread";
			}

			// Walks the whole file once for thread-unlocked-member: the data members and the function bodies it can look up.
			void Prepare(TSNode node)
			{
				const std::string type = Type(node);
				if (type == "field_declaration" && ts_node_is_null(FunctionDeclarator(Field(node, "declarator"))))
				{
					const std::string name = DeclaredName(Field(node, "declarator"));
					if (!name.empty())
						members.insert(name);
				}
				else if (type == "function_definition" && !ts_node_is_null(Field(node, "body")))
				{
					std::string name = FunctionName(node);
					const std::size_t scope = name.rfind("::");
					functions[scope == std::string::npos ? name : name.substr(scope + 2)] = Field(node, "body");
				}
				for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index)
					Prepare(ts_node_named_child(node, index));
			}

			bool WritesMember(TSNode node) const
			{
				const std::string type = Type(node);
				TSNode target{};
				if (type == "assignment_expression")
					target = Field(node, "left");
				else if (type == "update_expression")
					target = Field(node, "argument");
				if (!ts_node_is_null(target))
				{
					for (int guard = 0; guard < 8 && !ts_node_is_null(target); ++guard)
					{
						const std::string kind = Type(target);
						if (kind == "this")
							return true;
						if (kind == "identifier")
							return members.count(Text(target)) != 0;
						if (kind == "field_expression" || kind == "subscript_expression" || kind == "pointer_expression" || kind == "parenthesized_expression")
						{
							TSNode inner = Field(target, "argument");
							if (ts_node_is_null(inner) && ts_node_named_child_count(target) > 0)
								inner = ts_node_named_child(target, 0);
							target = inner;
							continue;
						}
						break;
					}
				}
				for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index)
					if (WritesMember(ts_node_named_child(node, index)))
						return true;
				return false;
			}

			// The body a thread starts: a lambda written in place, else a function of this file named in the arguments.
			bool ThreadBody(TSNode node, TSNode& body) const
			{
				if (Type(node) == "lambda_expression")
				{
					body = Field(node, "body");
					return !ts_node_is_null(body);
				}
				if (Type(node) == "identifier" || Type(node) == "qualified_identifier" || Type(node) == "field_identifier")
				{
					std::string name = Text(node);
					const std::size_t scope = name.rfind("::");
					if (scope != std::string::npos)
						name = name.substr(scope + 2);
					const auto found = functions.find(name);
					if (found != functions.end())
					{
						body = found->second;
						return true;
					}
				}
				for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index)
					if (ThreadBody(ts_node_named_child(node, index), body))
						return true;
				return false;
			}

			void CheckThreadStart(TSNode node, const std::string& symbol)
			{
				if (!On("thread-unlocked-member") || !threadLines.insert(Line(node)).second)
					return;
				TSNode body{};
				if (!ThreadBody(node, body))
					return;
				const std::string text = Text(body);
				if (text.find("lock_guard") != std::string::npos || text.find("scoped_lock") != std::string::npos || text.find("unique_lock") != std::string::npos)
					return;
				if (WritesMember(body))
					Add("thread-unlocked-member", node, symbol, "The thread writes a member without a lock in scope. Fix: take a std::lock_guard (or scoped_lock) on the member's mutex before the write.");
			}

			void CheckThreadJoined(TSNode node, const std::string& symbol)
			{
				if (!On("thread-never-joined"))
					return;
				std::vector<std::string> names;
				if (Type(node) == "field_declaration")
					names.push_back(DeclaredName(Field(node, "declarator")));
				else
					for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index)
					{
						const TSNode child = ts_node_named_child(node, index);
						const std::string kind = Type(child);
						if (kind == "identifier" || kind == "init_declarator" || kind == "function_declarator" || kind == "pointer_declarator" || kind == "reference_declarator")
							names.push_back(DeclaredName(child));
					}
				for (const std::string& name : names)
				{
					if (name.empty())
						continue;
					bool handled = false;
					for (const std::string& use : { name + ".join(", name + "->join(", name + ".detach(", name + "->detach(", "std::move(" + name + ")" })
						handled = handled || source.find(use) != std::string::npos;
					if (!handled)
						Add("thread-never-joined", node, symbol, "The std::thread " + name + " is never joined or detached; its destructor terminates the program. Fix: call " + name + ".join() before it goes out of scope.");
				}
			}

			void CheckBuiltIn(TSNode node, const std::string& type, const std::string& symbol, const std::string& className)
			{
				if (type == "class_specifier" || type == "struct_specifier")
				{
					const std::string name = Text(Field(node, "name"));
					if (!ts_node_is_null(Field(node, "body")) && IsPlain(name) && !IsPascal(name))
						Add("naming-class", node, symbol, "The " + std::string(type == "class_specifier" ? "class " : "struct ") + name + " is not PascalCase. Fix: rename it, for example " + (std::isalpha(static_cast<unsigned char>(name[0])) != 0 ? std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])))) + name.substr(1) : name) + ".");
				}
				else if (type == "function_definition")
				{
					std::string name = FunctionName(node);
					const std::size_t scope = name.rfind("::");
					if (scope != std::string::npos || !className.empty())
					{
						if (scope != std::string::npos)
							name = name.substr(scope + 2);
						if (IsPlain(name) && !IsPascal(name))
							Add("naming-method", node, symbol, "The method " + name + " is not PascalCase. Fix: rename it, for example " + std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])))) + name.substr(1) + ".");
					}
				}
				else if (type == "field_declaration" && !className.empty())
				{
					const TSNode method = FunctionDeclarator(Field(node, "declarator"));
					if (!ts_node_is_null(method))
					{
						const std::string name = Text(Field(method, "declarator"));
						if (IsPlain(name) && !IsPascal(name))
							Add("naming-method", node, symbol, "The method " + name + " is not PascalCase. Fix: rename it, for example " + std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])))) + name.substr(1) + ".");
					}
					else
					{
						const std::string name = DeclaredName(Field(node, "declarator"));
						if (IsPlain(name) && !IsCamel(name) && !IsConstantName(name))
							Add("naming-member", node, symbol, "The data member " + name + " is not camelCase. Fix: rename it, for example without a prefix or underscore, starting with a lower-case letter.");
					}
					if (IsThreadType(node))
						CheckThreadJoined(node, symbol);
				}
				else if (type == "call_expression")
				{
					const std::string function = Text(Field(node, "function"));
					if (function == "CREATE_THREAD" || function == "std::thread")
						CheckThreadStart(node, symbol);
				}
				else if (type == "for_statement")
				{
					const TSNode initializer = Field(node, "initializer");
					if (!ts_node_is_null(initializer))
						forInitializers.insert(ts_node_start_byte(initializer));
				}
				else if (type == "return_statement")
				{
					for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index)
					{
						const TSNode value = ts_node_named_child(node, index);
						const std::string kind = Type(value);
						if (kind == "comment")
							continue;
						if (kind == "binary_expression" || kind == "conditional_expression")
							Add("my-return-parens", node, symbol, "return " + Text(value).substr(0, 60) + " is a computed value without parentheses. Fix: return (" + Text(value).substr(0, 60) + ");");
						break;
					}
				}
				if (type == "declaration" && IsThreadType(node))
				{
					CheckThreadJoined(node, symbol);
					CheckThreadStart(node, symbol);
				}
				if (!symbol.empty() && (type == "declaration" || type == "parameter_declaration"))
				{
					std::vector<std::string> names;
					if (type == "parameter_declaration")
						names.push_back(DeclaredName(Field(node, "declarator")));
					else
						for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index)
						{
							const std::string kind = Type(ts_node_named_child(node, index));
							if (kind == "identifier" || kind == "init_declarator" || kind == "pointer_declarator" || kind == "reference_declarator" || kind == "array_declarator")
								names.push_back(DeclaredName(ts_node_named_child(node, index)));
						}
					const bool loopCounter = forInitializers.count(ts_node_start_byte(node)) != 0;
					for (const std::string& name : names)
						if (name.size() == 1 && std::isalpha(static_cast<unsigned char>(name[0])) != 0 && !(loopCounter && (name == "i" || name == "j" || name == "k")))
							Add("my-descriptive-names", node, symbol, "The variable " + name + " has a one-letter name. Fix: name what it holds (for example index, count, speed); only i, j and k in a for-header may stay short.");
				}
			}

			void Visit(TSNode node, const std::string& symbol, const std::string& className, bool topLevel)
			{
				const std::string type = Type(node);
				if (!naming.empty())
					CheckNaming(node, type, symbol);
				CheckBuiltIn(node, type, symbol, className);
				if (!banned.empty())
					CheckBanned(node, type, symbol);
				std::string inside = symbol;
				std::string inClass = className;
				bool isTest = false;
				if (type == "function_definition")
				{
					inside = FunctionName(node);
					Function(node, inside);
					std::string suite;
					std::string testName;
					if (IsTestMacro(inside) && TestNames(node, suite, testName))
					{
						isTest = true;
						inside = suite + "." + testName;
						CheckTest(node, suite, testName);
					}
				}
				else if (type == "class_specifier" || type == "struct_specifier")
				{
					const TSNode name = Field(node, "name");
					if (!ts_node_is_null(name))
						inClass = Text(name);
				}
				else if (type == "catch_clause")
				{
					const TSNode parameters = Field(node, "parameters");
					if (!ts_node_is_null(parameters) && Text(parameters).find("...") != std::string::npos)
						Add("catch-all", node, symbol, "catch (...) hides every error, including ones that should stop the program.");
					const TSNode body = Field(node, "body");
					bool empty = !ts_node_is_null(body);
					for (uint32_t index = 0; empty && index < ts_node_named_child_count(body); ++index)
						empty = Type(ts_node_named_child(body, index)) == "comment";
					if (empty)
						Add("empty-catch", node, symbol, "The catch block is empty: the error is swallowed without a trace.");
				}
				else if (type == "goto_statement")
					Add("goto", node, symbol, "goto makes the chain hard to follow and to test.");
				else if (type == "switch_statement")
				{
					const TSNode body = Field(node, "body");
					bool hasDefault = false;
					for (uint32_t index = 0; !ts_node_is_null(body) && index < ts_node_named_child_count(body); ++index)
					{
						const TSNode child = ts_node_named_child(body, index);
						hasDefault = hasDefault || (Type(child) == "case_statement" && Text(child).rfind("default", 0) == 0);
					}
					if (!hasDefault)
						Add("switch-no-default", node, symbol, "switch without default: a new enum value or a bad input passes silently.");
				}
				else if (type == "binary_expression")
				{
					const std::string op = Type(Field(node, "operator"));
					if (op == "==" || op == "!=")
					{
						const auto floating = [&](TSNode side)
						{
							if (Type(side) != "number_literal")
								return false;
							const std::string text = Text(side);
							return text.find('.') != std::string::npos && text.find("0x") == std::string::npos;
						};
						if (floating(Field(node, "left")) || floating(Field(node, "right")))
							Add("float-equality", node, symbol, "Floating-point compared with " + op + ": compare against a tolerance instead.");
					}
				}
				else if (type == "using_declaration" && header && Text(node).find("namespace") != std::string::npos && symbol.empty())
					Add("using-namespace-header", node, symbol, "using namespace in a header leaks into every file that includes it.");
				else if (type == "comment")
				{
					const std::string text = Text(node);
					for (const char* word : { "TODO", "FIXME", "HACK", "XXX", "BUG" })
						if (text.find(word) != std::string::npos)
						{
							Add("todo", node, symbol, std::string(word) + " left in the code: " + text.substr(0, 90));
							break;
						}
					if (text.rfind("//", 0) == 0)
					{
						const std::string body = text.substr(2);
						const std::size_t last = body.find_last_not_of(" \t\r");
						if (last != std::string::npos && (body[last] == ';' || body[last] == '{' || body[last] == '}') && body.find('(') != std::string::npos)
							Add("commented-code", node, symbol, "Commented-out code: version control keeps the old lines.");
					}
				}
				else if (type == "call_expression")
				{
					const TSNode function = Field(node, "function");
					CheckTestCall(node, symbol);
					if (Type(function) == "field_expression" && Text(Field(function, "field")) == "detach")
						Add("detached-thread", node, symbol, "A detached thread outlives its owner: nobody joins it, stops it or sees it fail.");
				}
				(void)topLevel;
				testDepth += (isTest ? 1 : 0);
				for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index)
					Visit(ts_node_named_child(node, index), inside, inClass, false);
				testDepth -= (isTest ? 1 : 0);
			}
		};

		bool IsSource(const fs::path& path)
		{
			static const std::set<std::string> extensions = { ".h", ".hh", ".hpp", ".hxx", ".inl", ".c", ".cc", ".cpp", ".cxx" };
			std::string extension = path.extension().string();
			std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return extensions.count(extension) != 0;
		}

		bool Skipped(const std::string& name)
		{
			static const std::set<std::string> folders = { ".git", ".vs", "out", "build", "bin", "obj", "third_party", "external", "ExternalLibraries",
				"node_modules", "_deps", "_beta_zips", "EXPORTED" };
			return folders.count(name) != 0 || name.rfind("build-", 0) == 0 || name.rfind("cmake-build", 0) == 0;
		}

		std::string Now()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[32];
			std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
			return text;
		}

		std::string Escape(const std::string& text)
		{
			std::string out;
			for (const char c : text)
				switch (c)
				{
				case '&': out += "&amp;"; break;
				case '<': out += "&lt;"; break;
				case '>': out += "&gt;"; break;
				case '"': out += "&quot;"; break;
				default: out += c;
				}
			return out;
		}

		std::map<std::string, int> CountByCheck(const StaticRun& run)
		{
			std::map<std::string, int> counts;
			for (const StaticFinding& finding : run.findings)
				++counts[finding.check];
			return counts;
		}

		// The catalogue in order, then the team's own rules the run used.
		const StaticCheck* RunCheck(const StaticRun& run, const std::string& id)
		{
			for (const StaticCheck& info : run.checkInfo)
				if (info.id == id)
					return &info;
			return FindStaticCheck(id);
		}

		// "Style guide §3.2" as a Markdown link when the source has a url.
		std::string CitationMarkdown(const RuleCitation& citation)
		{
			const std::string label = citation.Label().empty() ? citation.url : citation.Label();
			return (citation.url.empty() ? label : "[" + label + "](" + citation.url + ")");
		}

		std::string CitationHtml(const RuleCitation& citation)
		{
			const std::string label = Escape(citation.Label().empty() ? citation.url : citation.Label());
			const bool linkable = citation.url.rfind("http://", 0) == 0 || citation.url.rfind("https://", 0) == 0 || citation.url.rfind("file:", 0) == 0;
			return (linkable ? "<a href=\"" + Escape(citation.url) + "\">" + label + "</a>" : label);
		}

		std::vector<StaticCheck> ReportChecks(const StaticRun& run)
		{
			std::vector<StaticCheck> checks = StaticCatalogue();
			for (StaticCheck& check : checks)
				if (const StaticCheck* info = RunCheck(run, check.id))
					check = *info;
			for (const std::string& id : run.checks)
				if (RunCheck(run, id) != nullptr && std::none_of(checks.begin(), checks.end(), [&](const StaticCheck& known) { return known.id == id; }))
					checks.push_back(*RunCheck(run, id));
			return checks;
		}
	}

	const std::vector<StaticCheck>& StaticCatalogue()
	{
		static const std::vector<StaticCheck> catalogue = {
			{ "empty-catch", "Empty catch block", "Risky constructs", 0, "error", "An error is swallowed and the program goes on as if nothing happened." },
			{ "catch-all", "catch (...)", "Risky constructs", 0, "warning", "Every exception is caught, including ones that should stop the program." },
			{ "switch-no-default", "switch without default", "Risky constructs", 1, "warning", "A new enum value or a bad input passes through silently." },
			{ "float-equality", "Floating-point ==", "Risky constructs", 0, "warning", "Rounding makes exact comparison of floating-point values unreliable." },
			{ "goto", "goto", "Risky constructs", 1, "warning", "Jumps make the chain hard to follow and to test." },
			{ "detached-thread", "Detached thread", "Concurrency", 0, "error", "Nobody joins it, stops it or sees it fail; it can outlive what it uses." },
			{ "naming-class", "Class or struct name not PascalCase", "Naming", 1, "warning", "Team convention: types are PascalCase, so a name tells a type from a variable at a glance." },
			{ "naming-method", "Method name not PascalCase", "Naming", 1, "warning", "Team convention: methods are PascalCase, so calls read the same across the code base." },
			{ "naming-member", "Data member not camelCase", "Naming", 1, "warning", "Team convention: data members are camelCase, without prefix or underscore." },
			{ "naming-file", "File name not PascalCase", "Naming", 1, "warning", "Team convention: a source file is named like the type it holds, in PascalCase." },
			{ "thread-unlocked-member", "Thread writes a member without a lock", "Concurrency", 1, "warning", "Another thread reads the member at the same time: without a lock_guard the write is a data race." },
			{ "thread-never-joined", "std::thread never joined", "Concurrency", 1, "warning", "A std::thread that is destroyed before join() or detach() terminates the program." },
			{ "my-return-parens", "Computed return without parentheses", "My style", 2, "note", "Personal taste: a returned calculation reads as one value when it is wrapped in parentheses." },
			{ "my-descriptive-names", "One-letter variable name", "My style", 2, "note", "Personal taste: a name says what the value is; only i, j and k in a for-header are short on purpose." },
			{ "long-function", "Long function", "Size and complexity", 1, "warning", "Long functions hide bugs and are hard to test as a whole." },
			{ "complexity", "High complexity", "Size and complexity", 1, "warning", "Many paths through one function: each one needs its own test." },
			{ "deep-nesting", "Deep nesting", "Size and complexity", 2, "note", "Blocks inside blocks are hard to read; return early or split." },
			{ "many-parameters", "Many parameters", "Size and complexity", 2, "note", "Easy to pass in the wrong order; a struct names them." },
			{ "large-file", "Large file", "Size and complexity", 3, "note", "One file doing many things is slow to build and to review." },
			{ "using-namespace-header", "using namespace in a header", "Headers and includes", 1, "warning", "It leaks names into every file that includes the header." },
			{ "header-guard", "Header without #pragma once or a guard", "Headers and includes", 0, "error", "Included twice, it redefines everything in it." },
			{ "todo", "TODO, FIXME, HACK", "Hygiene", 2, "note", "Work left for later that nobody tracks." },
			{ "commented-code", "Commented-out code", "Hygiene", 3, "note", "Version control keeps old lines; comments with code go stale." },
			{ "test-no-assertion", "Test without an assertion", "Test design", 0, "warning", "A test case states its expected result (TD3: basis, model, coverage items, cases); without EXPECT_ or ASSERT_ it runs code and verifies nothing." },
			{ "test-constant-assertion", "Assertion that cannot fail", "Test design", 0, "warning", "EXPECT_TRUE(true) or comparing a value with itself covers no coverage item (TD2); the test passes whatever the code does." },
			{ "test-name-vague", "Test name does not say what it covers", "Test design", 1, "note", "A test case belongs to one coverage item (TD2); a name like Test1 or Works hides which class, boundary or rule it covers." },
			{ "test-disabled", "Disabled test", "Test design", 1, "warning", "A DISABLED_ test leaves its coverage item uncovered without anyone seeing it; fix it, delete it or track it." },
			{ "test-sleep", "Sleep in a test", "Test design", 1, "warning", "A fixed wait makes the result depend on timing (flaky) and slows every run; wait for the event instead." },
			{ "test-float-expect-eq", "EXPECT_EQ on a floating-point value", "Test design", 1, "warning", "Boundary values (BVA) of measured quantities are compared with EXPECT_DOUBLE_EQ or EXPECT_NEAR, because rounding breaks exact equality." },
			{ "test-many-assertions", "Test with many assertions", "Test design", 2, "note", "One test case covers one coverage item (TD3); many assertions usually mean several equivalence classes or rules in one test, so a failure does not say which." },
		};
		return catalogue;
	}

	namespace
	{
		// Rules of the team's own, announced by the engine. Entries are only ever added, so a pointer handed out stays valid.
		std::mutex customMutex;
		std::deque<StaticCheck> customChecks;
	}

	const StaticCheck* FindStaticCheck(const std::string& id)
	{
		for (const StaticCheck& check : StaticCatalogue())
			if (check.id == id)
				return &check;
		std::lock_guard<std::mutex> lock(customMutex);
		for (auto it = customChecks.rbegin(); it != customChecks.rend(); ++it)   // the latest announcement of an id wins
			if (it->id == id)
				return &*it;
		return nullptr;
	}

	void RegisterRuleChecks(const std::vector<StaticCheck>& checks)
	{
		std::lock_guard<std::mutex> lock(customMutex);
		for (const StaticCheck& check : checks)
		{
			const auto same = std::find_if(customChecks.rbegin(), customChecks.rend(), [&](const StaticCheck& known) { return known.id == check.id; });
			if (same != customChecks.rend() && same->name == check.name && same->level == check.level && same->severity == check.severity && same->why == check.why)
				continue;
			if (customChecks.size() < 512)   // a safety cap; the reports carry their own copy of this
				customChecks.push_back(check);
		}
	}

	const RuleCitation* CheckCitation(const StaticRun& run, const std::string& checkId)
	{
		const auto found = run.citations.find(checkId);
		if (found != run.citations.end() && !found->second.Empty())
			return &found->second;
		for (const StaticFinding& finding : run.findings)
			if (finding.check == checkId && !finding.citation.Empty())
				return &finding.citation;
		return nullptr;
	}

	std::string FindingSeverity(const StaticFinding& finding)
	{
		if (!finding.severity.empty())
			return finding.severity;
		const StaticCheck* check = FindStaticCheck(finding.check);
		return (check != nullptr ? check->severity : std::string("note"));
	}

	std::vector<std::string> StaticChecksUpTo(int level)
	{
		std::vector<std::string> ids;
		for (const StaticCheck& check : StaticCatalogue())
			if (check.level <= level && check.id != "naming-file")   // ships switched off: most repositories use lower-case file names; rules.json turns it on
				ids.push_back(check.id);
		return ids;
	}

	bool StaticPathScanned(const std::string& relPath)
	{
		std::size_t start = 0;
		while (true)
		{
			const std::size_t slash = relPath.find('/', start);
			if (slash == std::string::npos)
				break;
			if (Skipped(relPath.substr(start, slash - start)))
				return false;
			start = slash + 1;
		}
		return IsSource(fs::path(relPath.substr(start)));
	}

	std::vector<std::string> StaticFilesUnder(const std::string& root, const std::vector<std::string>& relPaths)
	{
		std::vector<std::string> files;
		std::error_code error;
		const fs::path base(root);
		const auto add = [&](const fs::path& path)
		{
			if (IsSource(path))
				files.push_back(ToUtf8(fs::relative(path, base, error)));
		};
		std::vector<fs::path> starts;
		if (relPaths.empty())
			starts.push_back(base);
		for (const std::string& relPath : relPaths)
			starts.push_back(base / relPath);
		for (const fs::path& start : starts)
		{
			if (fs::is_regular_file(start, error))
			{
				add(start);
				continue;
			}
			fs::recursive_directory_iterator it(start, fs::directory_options::skip_permission_denied, error), end;
			for (; !error && it != end; it.increment(error))
			{
				if (it->is_directory(error) && Skipped(it->path().filename().string()))
				{
					it.disable_recursion_pending();
					continue;
				}
				if (it->is_regular_file(error))
					add(it->path());
			}
			error.clear();
		}
		std::sort(files.begin(), files.end());
		files.erase(std::unique(files.begin(), files.end()), files.end());
		return files;
	}

	std::vector<StaticFinding> CheckSource(const std::string& relPath, const std::string& source, const std::vector<std::string>& checks,
		const RuleSet* rules)
	{
		std::vector<StaticFinding> findings;
		const std::set<std::string> on(checks.begin(), checks.end());
		Limits limits;
		std::vector<NamingRule> naming;
		std::vector<std::pair<const Rule*, std::shared_ptr<const std::regex>>> patterns;
		std::vector<BannedRule> banned;
		std::vector<const Rule*> includeRules;
		std::vector<const Rule*> headerRules;
		if (rules != nullptr)
		{
			limits.longFunction = rules->LimitOf("long-function", limits.longFunction);
			limits.deepNesting = rules->LimitOf("deep-nesting", limits.deepNesting);
			limits.manyParameters = rules->LimitOf("many-parameters", limits.manyParameters);
			limits.complexity = rules->LimitOf("complexity", limits.complexity);
			limits.largeFile = rules->LimitOf("large-file", limits.largeFile);
			limits.testAssertions = rules->LimitOf("test-many-assertions", limits.testAssertions);
			std::vector<StaticCheck> announced;
			for (const Rule& rule : rules->rules)
			{
				if (rule.kind == RuleKind::Static || rule.kind == RuleKind::Pr)
					continue;   // pr rules check the pull request, not the code (CheckPullRequest)
				announced.push_back({ rule.id, rule.title, "Rules", rule.level, rule.severity, rule.message.empty() ? rule.title : rule.message });
				if (on.count(rule.id) == 0)
					continue;
				if (rule.kind == RuleKind::Include || rule.kind == RuleKind::BannedApi || rule.kind == RuleKind::FileHeader)
				{
					if (!FileRules::Matches(relPath, rule.files))
						continue;
					if (rule.kind == RuleKind::Include)
						includeRules.push_back(&rule);
					else if (rule.kind == RuleKind::BannedApi)
						banned.push_back({ &rule, rule.match == "identifier", rule.members });
					else
						headerRules.push_back(&rule);
					continue;
				}
				const std::shared_ptr<const std::regex> expression = CompiledRegex(rule.pattern);
				if (!expression)
					continue;   // checked when the rules were read; one that still fails is skipped
				if (rule.kind == RuleKind::Naming)
					naming.push_back({ rule.id, rule.title, rule.symbol, rule.message, rule.pattern, expression });
				else if (FileRules::Matches(relPath, rule.files))
					patterns.emplace_back(&rule, expression);
			}
			RegisterRuleChecks(announced);
		}
		std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(), ts_parser_delete);
		ts_parser_set_language(parser.get(), tree_sitter_cpp());
		std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
			ts_parser_parse_string(parser.get(), nullptr, source.data(), static_cast<uint32_t>(source.size())), ts_tree_delete);
		if (!tree)
			return findings;
		const fs::path path(relPath);
		std::string extension = path.extension().string();
		const bool header = extension == ".h" || extension == ".hh" || extension == ".hpp" || extension == ".hxx";
		Walker walker{ source, relPath, on, findings, header, limits, std::move(naming), std::move(banned), {}, {}, {}, {}, {} };
		const TSNode root = ts_tree_root_node(tree.get());
		if (on.count("thread-unlocked-member"))
			walker.Prepare(root);
		if (on.count("naming-file") && !path.stem().empty() && !Walker::IsPascal(path.stem().string()))
		{
			std::string suggestion;
			bool upper = true;
			for (const char letter : path.stem().string())
			{
				if (!std::isalnum(static_cast<unsigned char>(letter)))
				{
					upper = true;
					continue;
				}
				suggestion += (upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(letter))) : letter);
				upper = false;
			}
			findings.push_back({ "naming-file", relPath, 1, 1, "", "The file name " + path.filename().string() + " is not PascalCase. Fix: rename it to " + suggestion + extension + "." });
		}
		walker.Visit(root, "", "", true);
		if (!includeRules.empty())
		{
			std::vector<IncludeLine> includes;
			CollectIncludes(root, source, includes, 0);
			for (const Rule* rule : includeRules)
				CheckIncludes(*rule, includes, relPath, findings);
		}
		for (const Rule* rule : headerRules)
			CheckFileHeader(*rule, source, relPath, findings);
		const int lines = static_cast<int>(std::count(source.begin(), source.end(), '\n')) + 1;
		if (on.count("large-file") && lines > limits.largeFile)
			findings.push_back({ "large-file", relPath, 1, 1, "", relPath + " has " + std::to_string(lines) + " lines (limit " + std::to_string(limits.largeFile) + ")." });
		if (on.count("header-guard") && header)
		{
			const bool pragma = source.find("#pragma once") != std::string::npos;
			bool guard = false;
			for (uint32_t index = 0; index < ts_node_named_child_count(root) && !guard; ++index)
			{
				const std::string type = Type(ts_node_named_child(root, index));
				if (type == "comment")
					continue;
				guard = type == "preproc_ifdef";
				break;
			}
			if (!pragma && !guard)
				findings.push_back({ "header-guard", relPath, 1, 1, "", "No #pragma once and no include guard." });
		}
		if (!patterns.empty())
		{
			std::istringstream lines(source);
			std::string text;
			for (int number = 1; std::getline(lines, text); ++number)
				for (const auto& [rule, expression] : patterns)
					if (text.size() <= kLongestPatternLine && SearchMatches(text, *expression))
						findings.push_back({ rule->id, relPath, number, number, "", rule->message.empty() ? ("Matches the rule \"" + rule->title + "\".") : rule->message, std::string() });
		}
		if (rules != nullptr)
			for (StaticFinding& finding : findings)
			{
				const Rule* rule = rules->Find(finding.check);
				const StaticCheck* check = FindStaticCheck(finding.check);
				if (rule != nullptr && (rule->kind != RuleKind::Static || check == nullptr || check->severity != rule->severity))   // the team's own rules always carry theirs
					finding.severity = rule->severity;
				if (rule != nullptr)
					finding.citation = rule->citation;
			}
		std::stable_sort(findings.begin(), findings.end(), [](const StaticFinding& a, const StaticFinding& b) { return a.line < b.line; });
		return findings;
	}

	StaticRun RunStaticChecks(const std::string& root, const std::vector<std::string>& files, const StaticOptions& options)
	{
		StaticRun run;
		run.root = root;
		run.started = Now();
		run.checks = options.checks.empty() ? (options.rules != nullptr ? options.rules->ChecksUpTo(1) : StaticChecksUpTo(1)) : options.checks;
		if (options.rules != nullptr)
		{
			// What the rules made of each check, kept in the run so its reports stay right when other rules are used later.
			for (const std::string& id : run.checks)
			{
				const Rule* rule = options.rules->Find(id);
				const StaticCheck* known = nullptr;
				for (const StaticCheck& check : StaticCatalogue())
					if (check.id == id)
						known = &check;
				if (rule == nullptr)
					continue;
				StaticCheck info = known != nullptr ? *known : StaticCheck{ id, rule->title, "Rules", rule->level, rule->severity,
					rule->message.empty() ? rule->title : rule->message };
				info.severity = rule->severity;
				info.level = rule->level;
				run.checkInfo.push_back(info);
				if (!rule->citation.Empty())
					run.citations[id] = rule->citation;
			}
		}
		const auto start = std::chrono::steady_clock::now();
		int done = 0;
		const bool scopedToLines = options.changedLines != nullptr && !options.changedLines->empty();
		for (const std::string& relPath : files)
		{
			if (options.cancelled && options.cancelled())
			{
				run.cancelled = true;
				break;
			}
			std::ifstream stream(fs::path(root) / relPath, std::ios::binary);
			if (stream)
			{
				std::ostringstream text;
				text << stream.rdbuf();
				const std::string source = text.str();
				if (source.size() < 4u * 1024u * 1024u)   // generated tables and amalgamations are not read
				{
					std::vector<StaticFinding> found = CheckSource(relPath, source, run.checks, options.rules);
					if (options.testChecksOnTestFiles && !IsTestFile(relPath))
						found.erase(std::remove_if(found.begin(), found.end(), [](const StaticFinding& finding) { return finding.check.rfind("test-", 0) == 0; }), found.end());
					if (scopedToLines)
					{
						const auto ranges = options.changedLines->find(relPath);
						if (ranges == options.changedLines->end())
							found.clear();   // not changed in the branch
						else
							found.erase(std::remove_if(found.begin(), found.end(), [&ranges](const StaticFinding& finding)
							{
								if (finding.line <= 0)
									return (ranges->second.empty() || ranges->second.front().first != 1);
								return !LinesTouchRanges(finding.line, finding.endLine, ranges->second);
							}), found.end());
					}
					run.findings.insert(run.findings.end(), found.begin(), found.end());
					run.lines += static_cast<int>(std::count(source.begin(), source.end(), '\n')) + 1;
					++run.files;
				}
			}
			if (options.progress)
				options.progress(++done, static_cast<int>(files.size()));
		}
		run.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		return run;
	}

	bool IsTestFile(const std::string& relPath)
	{
		std::string lower = relPath;
		std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
		if (lower.rfind("tests/", 0) == 0 || lower.rfind("test/", 0) == 0 || lower.find("/tests/") != std::string::npos || lower.find("/test/") != std::string::npos)
			return true;
		const std::size_t slash = lower.find_last_of('/');
		return (lower.find("test", slash == std::string::npos ? 0 : slash + 1) != std::string::npos);
	}

	bool LinesTouchRanges(int line, int endLine, const std::vector<std::pair<int, int>>& ranges)
	{
		const int last = (std::max)(line, endLine);
		for (const auto& range : ranges)
			if (line <= range.second && last >= range.first)
				return true;
		return false;
	}

	std::string FindingSentence(const StaticRun& run, const StaticFinding& finding)
	{
		std::string what = finding.message;
		for (char& letter : what)
			if (letter == '\n' || letter == '\r' || letter == '\t')
				letter = ' ';
		while (!what.empty() && (what.back() == '.' || what.back() == ' '))
			what.pop_back();
		std::string why;
		for (const StaticCheck& info : run.checkInfo)
			if (info.id == finding.check)
				why = info.why;
		if (why.empty())
			if (const StaticCheck* check = FindStaticCheck(finding.check))
				why = check->why;
		while (!why.empty() && (why.back() == '.' || why.back() == ' '))
			why.pop_back();
		if (!why.empty() && !what.empty() && what.find(why) == std::string::npos)
		{
			why[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(why[0])));
			return (what + ", because " + why + ".");
		}
		return (what + ".");
	}

	FindingsSummary SummarizeFindings(const StaticRun&, const std::vector<const StaticFinding*>& rows, std::size_t limit)
	{
		const auto rank = [](const StaticFinding& finding)
		{
			const std::string severity = FindingSeverity(finding);
			return (severity == "error" ? 0 : severity == "warning" ? 1 : 2);
		};
		std::vector<const StaticFinding*> sorted(rows.begin(), rows.end());
		std::stable_sort(sorted.begin(), sorted.end(), [&rank](const StaticFinding* left, const StaticFinding* right)
		{
			if (rank(*left) != rank(*right))
				return (rank(*left) < rank(*right));
			if (left->path != right->path)
				return (left->path < right->path);
			return (left->line < right->line);
		});
		FindingsSummary summary;
		summary.total = static_cast<int>(rows.size());
		std::map<std::string, int> totals;
		for (const StaticFinding* finding : rows)
			++totals[finding->path];
		for (std::size_t index = 0; index < sorted.size() && index < limit; ++index)
		{
			const StaticFinding& finding = *sorted[index];
			auto file = std::find_if(summary.files.begin(), summary.files.end(), [&finding](const SummarizedFile& entry) { return entry.path == finding.path; });
			if (file == summary.files.end())
			{
				summary.files.push_back(SummarizedFile{ finding.path, totals[finding.path], {} });
				file = summary.files.end() - 1;
			}
			file->shown.push_back(finding);
			++summary.shownCount;
		}
		for (SummarizedFile& file : summary.files)
			std::stable_sort(file.shown.begin(), file.shown.end(), [&rank](const StaticFinding& left, const StaticFinding& right)
			{
				if (rank(left) != rank(right))
					return (rank(left) < rank(right));
				return (left.line < right.line);
			});
		return summary;
	}

	std::string SummaryMarkdown(const StaticRun& run, const std::vector<const StaticFinding*>& rows, std::size_t limit)
	{
		const FindingsSummary summary = SummarizeFindings(run, rows, limit);
		std::ostringstream out;
		out << "## Top " << summary.shownCount << " of " << summary.total << " findings\n\n";
		for (const SummarizedFile& file : summary.files)
		{
			out << "### " << file.path << " (" << file.total << ")\n\n";
			for (const StaticFinding& finding : file.shown)
				out << "- " << finding.path << ":" << finding.line << " " << FindingSentence(run, finding) << "\n";
			out << "\n";
		}
		return out.str();
	}

	std::string StaticReportMarkdown(const StaticRun& run)
	{
		std::ostringstream out;
		out << "# Static checks · " << run.scope << "\n\n";
		out << run.started << " · " << run.files << " files · " << run.lines << " lines · " << run.findings.size() << " findings · "
			<< static_cast<int>(run.seconds * 10.0) / 10.0 << " s" << (run.cancelled ? " · stopped early" : "") << "\n\n";
		if (!run.findings.empty())
		{
			std::vector<const StaticFinding*> every;
			for (const StaticFinding& finding : run.findings)
				every.push_back(&finding);
			out << SummaryMarkdown(run, every, 10);
		}
		const std::map<std::string, int> counts = CountByCheck(run);
		out << "| Check | Category | Severity | Findings |\n|---|---|---|---|\n";
		for (const std::string& id : run.checks)
			if (const StaticCheck* check = RunCheck(run, id))
				out << "| " << check->name << " | " << check->category << " | " << check->severity << " | " << (counts.count(id) ? counts.at(id) : 0) << " |\n";
		std::string last;
		for (const StaticCheck& check : ReportChecks(run))
		{
			if (!counts.count(check.id))
				continue;
			out << "\n## " << check.name << "\n\n" << check.why << "\n\n";
			if (const RuleCitation* citation = CheckCitation(run, check.id))
				out << "Source: " << CitationMarkdown(*citation) << "\n\n";
			for (const StaticFinding& finding : run.findings)
				if (finding.check == check.id)
				{
					// A pull request finding of a commit or the description has no file: its symbol says where.
					const std::string where = finding.path.empty() ? std::string() : "`" + finding.path + ":" + std::to_string(finding.line) + "`";
					const std::string in = finding.symbol.empty() ? std::string() : (where.empty() ? "`" + finding.symbol + "`" : " in `" + finding.symbol + "`");
					out << "- " << where << in << ": " << finding.message << "\n";
				}
		}
		return out.str();
	}

	std::string StaticReportHtml(const StaticRun& run)
	{
		std::ostringstream out;
		const std::map<std::string, int> counts = CountByCheck(run);
		int errors = 0, warnings = 0, notes = 0;
		for (const StaticFinding& finding : run.findings)
		{
			const std::string severity = FindingSeverity(finding);
			errors += severity == "error";
			warnings += severity == "warning";
			notes += severity == "note";
		}
		out << "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><title>Static checks · " << Escape(run.scope) << "</title><style>"
			"body{font-family:system-ui,sans-serif;margin:32px;background:#111;color:#e8e8e8}h1{font-size:22px}h2{font-size:16px;margin-top:28px}"
			".m{color:#9a9a9a}.t{display:flex;gap:12px;margin:16px 0}.c{background:#1a1a1a;border:1px solid #2c2c2c;border-radius:10px;padding:12px 16px}"
			".n{font-size:26px;font-weight:600}table{border-collapse:collapse}td,th{padding:6px 10px;border-bottom:1px solid #2c2c2c;text-align:left}"
			"code{font-family:Consolas,monospace;font-size:12px;color:#d8c26a}.error{color:#f08a84}.warning{color:#e8b04a}.note{color:#7fb8f5}"
			"@media (prefers-color-scheme:light){body{background:#fff;color:#1a1a1a}.c{background:#f6f6f6;border-color:#ddd}td,th{border-color:#ddd}code{color:#8a6d00}}"
			"</style></head><body>";
		out << "<h1>Static checks · " << Escape(run.scope) << "</h1><p class=\"m\">" << Escape(run.started) << " · " << run.files << " files · " << run.lines
			<< " lines · " << static_cast<int>(run.seconds * 10.0) / 10.0 << " s · RedSquirrel " << kRedSquirrelVersion << (run.cancelled ? " · stopped early" : "") << "</p>";
		out << "<div class=\"t\"><div class=\"c\"><div class=\"n\">" << run.findings.size() << "</div>findings</div><div class=\"c\"><div class=\"n error\">" << errors
			<< "</div>errors</div><div class=\"c\"><div class=\"n warning\">" << warnings << "</div>warnings</div><div class=\"c\"><div class=\"n note\">" << notes << "</div>notes</div></div>";
		out << "<table><tr><th>Check</th><th>Category</th><th>Severity</th><th>Findings</th></tr>";
		for (const std::string& id : run.checks)
			if (const StaticCheck* check = RunCheck(run, id))
				out << "<tr><td>" << Escape(check->name) << "</td><td>" << Escape(check->category) << "</td><td class=\"" << check->severity << "\">" << check->severity
					<< "</td><td>" << (counts.count(id) ? counts.at(id) : 0) << "</td></tr>";
		out << "</table>";
		for (const StaticCheck& check : ReportChecks(run))
		{
			if (!counts.count(check.id))
				continue;
			const RuleCitation* citation = CheckCitation(run, check.id);
			out << "<h2 class=\"" << check.severity << "\">" << Escape(check.name) << " · " << counts.at(check.id) << "</h2><p class=\"m\">" << Escape(check.why)
				<< (citation != nullptr ? " · Source: " + CitationHtml(*citation) : std::string()) << "</p><ul>";
			for (const StaticFinding& finding : run.findings)
				if (finding.check == check.id)
					out << "<li><code>" << Escape(finding.path) << ":" << finding.line << "</code> " << (finding.symbol.empty() ? "" : "in <code>" + Escape(finding.symbol) + "</code> ")
						<< Escape(finding.message) << "</li>";
			out << "</ul>";
		}
		out << "</body></html>\n";
		return out.str();
	}

	std::string StaticReportSarif(const StaticRun& run)
	{
		Json rules = Json::array();
		for (const std::string& id : run.checks)
			if (const StaticCheck* check = RunCheck(run, id))
			{
				Json rule = { { "id", check->id }, { "name", check->name }, { "shortDescription", { { "text", check->name } } },
					{ "fullDescription", { { "text", check->why } } }, { "defaultConfiguration", { { "level", check->severity } } },
					{ "properties", { { "category", check->category }, { "level", "L" + std::to_string(check->level) } } } };
				// The team document the rule enforces: helpUri is what Visual Studio and VS Code open from the Error List.
				if (const RuleCitation* citation = CheckCitation(run, id))
				{
					if (!citation->url.empty())
						rule["helpUri"] = citation->url;
					rule["help"] = { { "text", "Source: " + (citation->Label().empty() ? citation->url : citation->Label()) } };
					rule["properties"]["source"] = citation->ToJson();
				}
				rules.push_back(rule);
			}
		Json results = Json::array();
		for (const StaticFinding& finding : run.findings)
		{
			Json result = { { "ruleId", finding.check }, { "level", FindingSeverity(finding) }, { "message", { { "text", finding.message } } },
				{ "locations", Json::array({ { { "physicalLocation", { { "artifactLocation", { { "uri", finding.path }, { "uriBaseId", "SRCROOT" } } },
					{ "region", { { "startLine", finding.line }, { "endLine", (std::max)(finding.line, finding.endLine) } } } } } } }) } };
			if (!finding.citation.Empty())
				result["properties"] = { { "source", finding.citation.Label() } };
			results.push_back(result);
		}
		std::string rootUri = "file:///" + ToUtf8(FromUtf8(run.root));
		if (rootUri.rfind("file:////", 0) == 0)
			rootUri.erase(7, 1);
		if (!rootUri.empty() && rootUri.back() != '/')
			rootUri += '/';
		const Json sarif = { { "$schema", "https://json.schemastore.org/sarif-2.1.0.json" }, { "version", "2.1.0" },
			{ "runs", Json::array({ { { "tool", { { "driver", { { "name", "RedSquirrel" }, { "version", kRedSquirrelVersion }, { "rules", rules } } } } },
				{ "originalUriBaseIds", { { "SRCROOT", { { "uri", rootUri } } } } }, { "results", results } } }) } };
		return sarif.dump(2) + "\n";
	}

	std::string StaticReportJUnit(const StaticRun& run)
	{
		const std::map<std::string, int> counts = CountByCheck(run);
		std::ostringstream out;
		out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<testsuite name=\"RedSquirrel static checks · " << Escape(run.scope) << "\" tests=\"" << run.checks.size()
			<< "\" failures=\"" << counts.size() << "\" time=\"" << run.seconds << "\">\n";
		for (const std::string& id : run.checks)
		{
			const StaticCheck* check = RunCheck(run, id);
			out << "  <testcase classname=\"static." << (check ? Escape(check->category) : "") << "\" name=\"" << Escape(id) << "\"";
			if (!counts.count(id))
			{
				out << "/>\n";
				continue;
			}
			out << ">\n    <failure message=\"" << counts.at(id) << " findings\">";
			for (const StaticFinding& finding : run.findings)
				if (finding.check == id)
					out << Escape(finding.path) << ":" << finding.line << " " << Escape(finding.message) << "\n";
			out << "</failure>\n  </testcase>\n";
		}
		out << "</testsuite>\n";
		return out.str();
	}

	std::string StaticReportCsv(const StaticRun& run)
	{
		const auto quote = [](const std::string& text)
		{
			std::string out = "\"";
			for (const char c : text)
				out += c == '"' ? std::string("\"\"") : std::string(1, c);
			return out + "\"";
		};
		std::ostringstream out;
		out << "check,severity,path,line,symbol,message\n";
		for (const StaticFinding& finding : run.findings)
			out << finding.check << "," << FindingSeverity(finding) << "," << quote(finding.path) << "," << finding.line << "," << quote(finding.symbol) << ","
				<< quote(finding.message) << "\n";
		return out.str();
	}

	std::string StaticReportJson(const StaticRun& run, int indent)
	{
		Json findings = Json::array();
		for (const StaticFinding& finding : run.findings)
			findings.push_back({ { "check", finding.check }, { "path", finding.path }, { "line", finding.line }, { "end", finding.endLine },
				{ "symbol", finding.symbol }, { "message", finding.message } });
		for (std::size_t index = 0; index < run.findings.size(); ++index)
		{
			if (!run.findings[index].severity.empty())
				findings[index]["severity"] = run.findings[index].severity;
			if (!run.findings[index].citation.Empty())
				findings[index]["source"] = run.findings[index].citation.ToJson();
		}
		Json info = Json::array();
		for (const StaticCheck& check : run.checkInfo)
		{
			Json entry = { { "id", check.id }, { "name", check.name }, { "category", check.category }, { "level", check.level },
				{ "severity", check.severity }, { "why", check.why } };
			const auto citation = run.citations.find(check.id);
			if (citation != run.citations.end() && !citation->second.Empty())
				entry["source"] = citation->second.ToJson();
			info.push_back(entry);
		}
		// Names its schema, so an agent or a script knows what it holds (rs schema get static-report).
		Json json = { { "$schema", "rs-schema/static-report.schema.json" }, { "version", 1 }, { "kind", "static" }, { "scope", run.scope }, { "root", run.root }, { "started", run.started }, { "seconds", run.seconds },
			{ "files", run.files }, { "lines", run.lines }, { "cancelled", run.cancelled }, { "checks", run.checks }, { "findings", findings } };
		if (!info.empty())
			json["checkInfo"] = info;
		return json.dump(indent);
	}

	bool StaticRunFromJson(const std::string& text, StaticRun& run)
	{
		const Json json = Json::parse(text, nullptr, false);
		if (!json.is_object() || !json.contains("kind") || !json["kind"].is_string() || json["kind"].get<std::string>() != "static")
			return false;
		run = {};
		run.scope = json.value("scope", std::string());
		run.root = json.value("root", std::string());
		run.started = json.value("started", std::string());
		run.seconds = json.value("seconds", 0.0);
		run.files = json.value("files", 0);
		run.lines = json.value("lines", 0);
		run.cancelled = json.value("cancelled", false);
		run.checks = json.value("checks", std::vector<std::string>());
		for (const Json& finding : json.value("findings", Json::array()))
		{
			run.findings.push_back({ finding.value("check", std::string()), finding.value("path", std::string()), finding.value("line", 0), finding.value("end", 0),
				finding.value("symbol", std::string()), finding.value("message", std::string()), finding.value("severity", std::string()) });
			if (finding.contains("source"))
				run.findings.back().citation = RuleCitation::FromJson(finding["source"]);
		}
		for (const Json& check : json.value("checkInfo", Json::array()))
		{
			run.checkInfo.push_back({ check.value("id", std::string()), check.value("name", std::string()), check.value("category", std::string()),
				check.value("level", 1), check.value("severity", std::string("note")), check.value("why", std::string()) });
			if (check.contains("source"))
			{
				const RuleCitation citation = RuleCitation::FromJson(check["source"]);
				if (!citation.Empty())
					run.citations[run.checkInfo.back().id] = citation;
			}
		}
		return true;
	}

	TaskId StartStaticChecksTask(TaskHub& hub, const std::string& title, const std::string& root, std::vector<std::string> files,
		StaticOptions options, std::function<void(StaticRun)> done, TaskLane lane)
	{
		return StartStaticChecksTask(hub, title, root, [files = std::move(files)] { return files; }, std::move(options), std::move(done), lane);
	}

	TaskId StartStaticChecksTask(TaskHub& hub, const std::string& title, const std::string& root, std::function<std::vector<std::string>()> listFiles,
		StaticOptions options, std::function<void(StaticRun)> done, TaskLane lane)
	{
		// The rules are copied into the task: the caller's set may be gone before the pool gets to it.
		std::shared_ptr<const RuleSet> rules = options.rules != nullptr ? std::make_shared<const RuleSet>(*options.rules) : nullptr;
		return hub.Submit(title, TaskKind::Checks, [root, listFiles = std::move(listFiles), options = std::move(options), done = std::move(done), rules](TaskContext& task)
		{
			const std::vector<std::string> files = listFiles ? listFiles() : std::vector<std::string>();
			task.Progress(0, static_cast<int>(files.size()));
			if (options.progress)
				options.progress(0, static_cast<int>(files.size()));
			StaticOptions mine = options;
			mine.rules = rules.get();
			// Asked between files: a held hub waits here, so a pause stops the run at a file boundary.
			mine.cancelled = [&task, asked = options.cancelled]
			{
				if (task.ShouldPause() && !task.WaitWhilePaused())
					return true;
				return (task.Cancelled() || (asked && asked()));
			};
			mine.progress = [&task, asked = options.progress](int finished, int total)
			{
				task.Progress(finished, total);
				if (asked)
					asked(finished, total);
			};
			StaticRun run = RunStaticChecks(root, files, mine);
			run.findingKeys = FindingKeys(root, run.findings);   // the lines as they are now, on this thread
			if (done)
				done(std::move(run));
		},
		SubmitOptions{ lane, std::string(), 0.0, true, ActionSource::Person });   // a check run is one action log entry when it ends
	}
}

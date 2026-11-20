#include <gtest/gtest.h>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// Two classes, structs or enums of one name in one namespace, defined in different files, are one type to the linker with
// two layouts to the compiler (an ODR violation: the linker merges their inline code and memory is corrupted). It happened
// with redsquirrel::PromptPart in ui/ and RSCore. This test reads the sources, brace by brace, and names every type that
// is defined in more than one file of ui/ and RSCore (the test sources included) outside an anonymous namespace.
//
// The reading is rough on purpose (no preprocessor, no templates): it only has to be fast and to notice a repeated name.

namespace
{
	bool IsIdentifierCharacter(char character)
	{
		return (std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_');
	}

	// Without comments, string and character literals (replaced by blanks, so the line structure stays).
	std::string WithoutLiterals(const std::string& text)
	{
		std::string out;
		out.reserve(text.size());
		std::size_t index = 0;
		while (index < text.size())
		{
			const char current = text[index];
			const char next = (index + 1 < text.size()) ? text[index + 1] : '\0';
			if (current == '/' && next == '/')
			{
				while (index < text.size() && text[index] != '\n')
					++index;
			}
			else if (current == '/' && next == '*')
			{
				index += 2;
				while (index + 1 < text.size() && !(text[index] == '*' && text[index + 1] == '/'))
					++index;
				index += 2;
				out += ' ';
			}
			else if (current == 'R' && next == '"' && (index == 0 || !IsIdentifierCharacter(text[index - 1])))
			{
				// R"delimiter( ... )delimiter"
				std::size_t open = text.find('(', index);
				if (open == std::string::npos)
					break;
				const std::string closing = ")" + text.substr(index + 2, open - index - 2) + "\"";
				const std::size_t end = text.find(closing, open);
				index = (end == std::string::npos) ? text.size() : end + closing.size();
				out += "\"\"";
			}
			else if (current == '"' || current == '\'')
			{
				// A digit separator (1'000) is not a character literal.
				if (current == '\'' && index > 0 && std::isalnum(static_cast<unsigned char>(text[index - 1])))
				{
					out += ' ';
					++index;
					continue;
				}
				++index;
				while (index < text.size() && text[index] != current && text[index] != '\n')
					index += (text[index] == '\\') ? 2 : 1;
				++index;
				out += (current == '"') ? "\"\"" : "''";
			}
			else
			{
				out += current;
				++index;
			}
		}
		return out;
	}

	struct Scope
	{
		bool isNamespace = false;
		bool isAnonymous = false;
		std::string name;
	};

	// The qualified names of the types this file defines in named namespaces.
	std::set<std::string> DefinedTypes(const std::string& source)
	{
		std::set<std::string> found;
		std::vector<Scope> stack;
		Scope pending;
		bool hasPending = false;
		std::size_t index = 0;
		const auto skipSpace = [&](std::size_t position)
		{
			while (position < source.size() && std::isspace(static_cast<unsigned char>(source[position])))
				++position;
			return position;
		};
		const auto readWord = [&](std::size_t& position)
		{
			std::string word;
			while (position < source.size() && (IsIdentifierCharacter(source[position]) || source[position] == ':'))
				word += source[position++];
			return word;
		};
		while (index < source.size())
		{
			const char current = source[index];
			if (current == '{')
			{
				stack.push_back(hasPending ? pending : Scope());
				hasPending = false;
				++index;
			}
			else if (current == '}')
			{
				if (!stack.empty())
					stack.pop_back();
				hasPending = false;
				++index;
			}
			else if (current == ';')
			{
				hasPending = false;
				++index;
			}
			else if (IsIdentifierCharacter(current) && (index == 0 || !IsIdentifierCharacter(source[index - 1])))
			{
				std::size_t position = index;
				const std::string word = readWord(position);
				index = position;
				if (word == "namespace")
				{
					position = skipSpace(position);
					const std::string name = readWord(position);
					position = skipSpace(position);
					if (position < source.size() && source[position] == '{')
					{
						pending = Scope();
						pending.isNamespace = true;
						pending.isAnonymous = name.empty();
						pending.name = name;
						hasPending = true;
					}
					index = position;
				}
				else if (word == "struct" || word == "class" || word == "union" || word == "enum")
				{
					position = skipSpace(position);
					std::string name = readWord(position);
					if (word == "enum" && (name == "class" || name == "struct"))
					{
						position = skipSpace(position);
						name = readWord(position);
					}
					if (name.empty() || name.find(':') != std::string::npos)
					{
						continue;   // an unnamed type, or a nested definition outside its class (A::B)
					}
					position = skipSpace(position);
					std::size_t afterName = position;
					const std::string next = readWord(afterName);
					if (next == "final")
						position = skipSpace(afterName);
					// A definition has its body ('{') before any ';' (a base list or an enum's type may come first).
					bool definition = false;
					if (position < source.size() && (source[position] == '{' || source[position] == ':'))
					{
						std::size_t scan = position;
						while (scan < source.size() && source[scan] != '{' && source[scan] != ';')
							++scan;
						definition = (scan < source.size() && source[scan] == '{');
						position = scan;
					}
					if (!definition)
						continue;
					bool plainNamespaces = true;
					std::string qualified;
					for (const Scope& scope : stack)
					{
						plainNamespaces = plainNamespaces && scope.isNamespace && !scope.isAnonymous;
						qualified += scope.name + "::";
					}
					if (plainNamespaces)
						found.insert(qualified + name);
					pending = Scope();   // the body is a type's, not a namespace's
					hasPending = true;
					index = position;
				}
			}
			else
				++index;
		}
		return found;
	}

	bool SkippedFolder(const std::string& name)
	{
		return (name == "third_party" || name == "out" || name == "_deps" || name == "node_modules" || name == "fixtures"
			|| name == "Fixtures" || name.rfind("build", 0) == 0 || name.rfind("cmake-", 0) == 0 || name.rfind('.', 0) == 0);
	}

	// Types allowed in two places, each with the reason. The GEAR logger is standard library only so it can move into
	// APACE as it is: it keeps its own copy of the log level, identical to the core's.
	const std::set<std::string>& KnownTwins()
	{
		static const std::set<std::string> twins = { "redsquirrel::LogLevel" };
		return twins;
	}
}

TEST(OneDefinition, ATypeNameIsDefinedInOneFileOnly)
{
	const std::filesystem::path tree = REDSQUIRREL_SOURCE_TREE;
	std::error_code problem;
	if (!std::filesystem::is_directory(tree / "ui", problem) || !std::filesystem::is_directory(tree / "RSCore", problem))
		GTEST_SKIP() << "the ui and RSCore sources are not beside the tests";
	std::map<std::string, std::set<std::string>> files;   // qualified type name -> files that define it
	for (const char* top : { "ui", "RSCore" })
	{
		std::filesystem::recursive_directory_iterator walk(tree / top, std::filesystem::directory_options::skip_permission_denied, problem);
		for (; walk != std::filesystem::recursive_directory_iterator(); walk.increment(problem))
		{
			if (problem)
				break;
			const std::filesystem::path& path = walk->path();
			if (walk->is_directory(problem))
			{
				if (SkippedFolder(path.filename().string()))
					walk.disable_recursion_pending();
				continue;
			}
			const std::string extension = path.extension().string();
			if (extension != ".h" && extension != ".hpp" && extension != ".cpp")
				continue;
			std::ifstream input(path, std::ios::binary);
			const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
			for (const std::string& type : DefinedTypes(WithoutLiterals(text)))
				files[type].insert(std::filesystem::relative(path, tree, problem).generic_string());
		}
	}
	std::ostringstream clashes;
	for (const auto& [type, where] : files)
	{
		if (where.size() < 2 || KnownTwins().count(type) > 0)
			continue;
		clashes << "\n  " << type << " is defined in";
		for (const std::string& file : where)
			clashes << "\n    " << file;
	}
	EXPECT_TRUE(clashes.str().empty()) << "Two definitions of one name are one type to the linker. Rename one of them:" << clashes.str();
}

TEST(OneDefinition, TheReaderFindsDefinitionsAndSkipsTheRest)
{
	const std::string source = WithoutLiterals(
		"namespace redsquirrel {\n"
		"  struct Plain { int a; };\n"
		"  class Derived final : public Plain { };\n"
		"  enum class Kind : int { One };\n"
		"  struct Forward;\n"
		"  enum Old : int;\n"
		"  namespace { struct Hidden { }; }\n"
		"  struct Outer { struct Inner { }; };\n"
		"  template <class T> struct Wrapper { };\n"
		"  void Use() { struct Local { }; struct Plain* pointer = nullptr; }\n"
		"  // struct Commented { };\n"
		"  const char* text = \"struct InString { };\";\n"
		"}\n");
	const std::set<std::string> found = DefinedTypes(source);
	EXPECT_EQ(found, (std::set<std::string>{ "redsquirrel::Plain", "redsquirrel::Derived", "redsquirrel::Kind", "redsquirrel::Outer", "redsquirrel::Wrapper" }));
}

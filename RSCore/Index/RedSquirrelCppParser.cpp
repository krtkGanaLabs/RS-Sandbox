#include "RedSquirrelCppParser.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include <tree_sitter/api.h>

extern "C" const TSLanguage* tree_sitter_cpp();

namespace redsquirrel
{
	const char* SymbolKindName(SymbolKind kind)
	{
		switch (kind)
		{
		case SymbolKind::Class: return "class";
		case SymbolKind::Struct: return "struct";
		case SymbolKind::Function: return "function";
		case SymbolKind::Method: return "method";
		case SymbolKind::Template: return "template";
		case SymbolKind::Concept: return "concept";
		case SymbolKind::Macro: return "macro";
		case SymbolKind::Module: return "module";
		case SymbolKind::Section: return "section";
		case SymbolKind::Field: return "field";
		}
		return "function";
	}

	namespace
	{
		constexpr int kMaxUnwrap = 8;
		constexpr int kMaxTypeNodes = 400;

		const std::unordered_set<std::string_view> kDeclaratorWrappers = {
			"pointer_declarator", "reference_declarator", "parenthesized_declarator", "array_declarator", "init_declarator" };
		const std::unordered_set<std::string_view> kNameNodes = {
			"identifier", "field_identifier", "qualified_identifier", "type_identifier", "destructor_name", "operator_name",
			"primitive_type" };
		constexpr std::string_view kAnonymousNamespace = "(anonymous)";
		constexpr std::string_view kGlobalScope = "(global)";   // the scope key of variables outside any namespace
		const std::unordered_set<std::string_view> kWaitNames = { "wait", "wait_for", "wait_until" };
		const std::unordered_set<std::string_view> kBuiltinTypes = {
			"void", "bool", "char", "signed", "unsigned", "short", "int", "long", "float", "double", "auto", "size_t",
			"std::size_t", "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
			"std::string", "string" };

		bool IsWordCharacter(char character)
		{
			return std::isalnum(static_cast<unsigned char>(character)) || character == '_';
		}

		bool IsIdentifier(std::string_view text)
		{
			if (text.empty() || !(std::isalpha(static_cast<unsigned char>(text[0])) || text[0] == '_' || text[0] == '~'))
				return false;
			return std::all_of(text.begin() + 1, text.end(), IsWordCharacter);
		}

		std::string_view Trim(std::string_view text)
		{
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
				text.remove_prefix(1);
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
				text.remove_suffix(1);
			return text;
		}

		std::string_view TrimEnd(std::string_view text, std::string_view characters)
		{
			while (!text.empty() && characters.find(text.back()) != std::string_view::npos)
				text.remove_suffix(1);
			return text;
		}

		bool StartsWith(std::string_view text, std::string_view prefix)
		{
			return text.substr(0, prefix.size()) == prefix;
		}

		std::string Join(const std::vector<std::string>& scope, std::string_view name = {})
		{
			std::string joined;
			for (const std::string& part : scope)
				joined += (joined.empty() ? "" : "::") + part;
			if (!name.empty())
				joined += (joined.empty() ? "" : "::") + std::string(name);
			return joined;
		}

		// Without a preprocessor, "static int IMGUI_CDECL Compare(...)" gives a name that spans two
		// tokens. A C++ name is one identifier, so the last token is the name; operators keep their space.
		std::string CleanSymbolName(std::string_view written)
		{
			written = Trim(written);
			if (written.empty() || IsIdentifier(written) || written.find("::") != std::string_view::npos ||
				StartsWith(written, "operator"))
				return std::string(written);
			const std::size_t lastSpace = written.find_last_of(" \t\r\n");
			const std::string_view tail = written.substr(lastSpace + 1);
			return std::string(IsIdentifier(tail) ? tail : written);
		}

		// "const std::shared_ptr<ns::Foo>&" becomes "ns::Foo"; builtins own no methods and are dropped.
		std::string CleanType(std::string_view text)
		{
			text = Trim(text);
			bool stripped = true;
			while (stripped)
			{
				stripped = false;
				for (const std::string_view qualifier : { "const ", "volatile ", "mutable ", "static ", "constexpr ", "inline " })
				{
					if (StartsWith(text, qualifier))
					{
						text = Trim(text.substr(qualifier.size()));
						stripped = true;
					}
				}
			}
			const std::string_view withoutPointers = TrimEnd(text, " *&");
			const std::size_t open = text.find('<');
			if (open != std::string_view::npos && !withoutPointers.empty() && withoutPointers.back() == '>')
			{
				const std::string_view inner = withoutPointers.substr(open + 1, withoutPointers.size() - open - 2);
				if (inner.find(',') == std::string_view::npos)   // map<K, V> has no single owning type
					text = Trim(inner);
			}
			text = Trim(TrimEnd(text, " *&"));
			if (text.empty() || kBuiltinTypes.count(text) > 0)
				return std::string();
			return std::string(text);
		}

		int LineOf(std::string_view text, std::size_t position)
		{
			return (static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(position), '\n')) + 1);
		}

		// The closing brace for the one at "opening", skipping braces in comments and strings.
		std::size_t MatchingBrace(std::string_view text, std::size_t opening)
		{
			int depth = 0;
			char quote = 0;
			for (std::size_t index = opening; index < text.size(); ++index)
			{
				const char character = text[index];
				const char following = index + 1 < text.size() ? text[index + 1] : '\0';
				if (quote != 0)
				{
					if (character == '\\')
						++index;
					else if (character == quote)
						quote = 0;
				}
				else if (character == '"' || character == '\'')
					quote = character;
				else if (character == '/' && following == '/')
				{
					const std::size_t newline = text.find('\n', index + 2);
					if (newline == std::string_view::npos)
						return std::string_view::npos;
					index = newline;
				}
				else if (character == '/' && following == '*')
				{
					const std::size_t end = text.find("*/", index + 2);
					if (end == std::string_view::npos)
						return std::string_view::npos;
					index = end + 1;
				}
				else if (character == '{')
					++depth;
				else if (character == '}' && --depth == 0)
					return index;
			}
			return std::string_view::npos;
		}

		class Walker
		{
		public:
			Walker(std::string_view source, ParsedFile& out) : source(source), out(out) {}

			void Visit(TSNode node, const std::vector<std::string>& scope, const std::string& enclosingFunction)
			{
				const std::string_view type = ts_node_type(node);
				if (type == "preproc_include")
				{
					OnInclude(node);
					return;
				}
				if (type == "namespace_definition")
				{
					// An anonymous namespace keeps its helpers local to the file; the name says so.
					const TSNode name = Field(node, "name");
					Children(node, Inner(scope, ts_node_is_null(name) ? std::string(kAnonymousNamespace) : Text(name)), enclosingFunction);
					return;
				}
				if (type == "class_specifier" || type == "struct_specifier")
				{
					OnClass(node, scope, type == "class_specifier");
					const TSNode name = Field(node, "name");
					const TSNode body = Field(node, "body");
					if (!ts_node_is_null(body))
					{
						const std::vector<std::string> inner = ts_node_is_null(name) ? scope : Inner(scope, Text(name));
						classScopes.insert(Join(inner));
						Children(body, inner, enclosingFunction);
					}
					return;
				}
				if (type == "function_definition")
				{
					const std::string qualifiedName = OnFunction(node, scope, true);
					const TSNode body = Field(node, "body");
					if (!ts_node_is_null(body))
						Children(body, scope, qualifiedName.empty() ? enclosingFunction : qualifiedName);
					return;
				}
				if (type == "declaration" || type == "field_declaration")
				{
					const TSNode declaredType = Field(node, "type");   // "struct ActiveRun { ... };" nested in a class or a function
					if (!ts_node_is_null(declaredType) && !ts_node_is_null(Field(declaredType, "body")))
						Visit(declaredType, scope, enclosingFunction);
					const bool inFunction = !enclosingFunction.empty() && type == "declaration";
					const TSNode prototype = FunctionDeclarator(node);
					if (!ts_node_is_null(prototype) && inFunction)
						OnLocalObject(node, prototype, enclosingFunction);   // "Axis axis(root);" is an object, not a prototype
					else if (!ts_node_is_null(prototype))
						OnFunction(node, scope, false);   // a prototype
					else
						OnVariable(node, scope, enclosingFunction, type == "field_declaration");
					if (inFunction && ts_node_is_null(prototype))
						Children(node, scope, enclosingFunction);   // calls in the initialiser, lambdas included
					return;
				}
				if (type == "call_expression")
					OnCall(node, enclosingFunction);   // and on into the arguments, for nested calls
				else if (type == "for_range_loop" && !enclosingFunction.empty())
					OnRangeFor(node, enclosingFunction);   // and on into the body
				else if ((type == "field_expression" || type == "identifier") && !enclosingFunction.empty())
					OnMemberUse(node, type == "field_expression", enclosingFunction);
				Children(node, scope, enclosingFunction);
			}

			// Every real file trips the grammar somewhere, so say how much of it was not read.
			std::string DescribeErrors(TSNode root) const
			{
				struct Region { int startLine; int endLine; std::string_view text; };
				std::vector<Region> regions;
				std::vector<TSNode> stack = { root };
				while (!stack.empty())
				{
					const TSNode node = stack.back();
					stack.pop_back();
					if (std::string_view(ts_node_type(node)) == "ERROR" || ts_node_is_missing(node))
					{
						regions.push_back({ Line(node), EndLine(node), TextView(node) });
						continue;
					}
					for (uint32_t index = ts_node_child_count(node); index-- > 0;)
						stack.push_back(ts_node_child(node, index));
				}
				if (regions.empty())
					return "file contains syntax errors; symbols may be partial";
				const int totalLines = (std::max)(EndLine(root), 1);
				int covered = 0;
				for (const Region& region : regions)
					covered += region.endLine - region.startLine + 1;
				const double share = 100.0 * covered / totalLines;
				std::string_view first = Trim(regions.front().text);
				first = first.substr(0, (std::min)(first.find_first_of(" \t\r\n"), std::size_t(32)));
				char message[256];
				std::snprintf(message, sizeof(message), "%d unparsed region(s) covering %.1f%% of lines (first starts at line %d near '%s'); %s",
					static_cast<int>(regions.size()), share, regions.front().startLine,
					first.empty() ? "?" : std::string(first).c_str(), share >= 50.0 ? "largely unparsed" : "symbols may be partial");
				return message;
			}

		private:
			static TSNode Field(TSNode node, std::string_view field)
			{
				return ts_node_child_by_field_name(node, field.data(), static_cast<uint32_t>(field.size()));
			}

			static std::vector<std::string> Inner(const std::vector<std::string>& scope, std::string name)
			{
				std::vector<std::string> inner = scope;
				inner.push_back(std::move(name));
				return inner;
			}

			static int Line(TSNode node) { return (static_cast<int>(ts_node_start_point(node).row) + 1); }
			static int EndLine(TSNode node) { return (static_cast<int>(ts_node_end_point(node).row) + 1); }

			std::string_view TextView(TSNode node) const
			{
				const uint32_t start = ts_node_start_byte(node);
				return source.substr(start, ts_node_end_byte(node) - start);
			}

			std::string Text(TSNode node) const { return std::string(TextView(node)); }

			static SourceSpan Span(TSNode node)
			{
				const TSPoint start = ts_node_start_point(node);
				const TSPoint end = ts_node_end_point(node);
				return { static_cast<int>(start.row) + 1, static_cast<int>(start.column), static_cast<int>(end.row) + 1,
					static_cast<int>(end.column) };
			}

			void Children(TSNode node, const std::vector<std::string>& scope, const std::string& enclosingFunction)
			{
				const uint32_t count = ts_node_named_child_count(node);
				for (uint32_t index = 0; index < count; ++index)
					Visit(ts_node_named_child(node, index), scope, enclosingFunction);
			}

			// The wrapped declarator; a return-type reference ("T& make()") has it without a field name.
			static TSNode InnerDeclarator(TSNode node)
			{
				const TSNode inner = Field(node, "declarator");
				if (!ts_node_is_null(inner))
					return inner;
				if (ts_node_named_child_count(node) == 1)
					return ts_node_named_child(node, 0);
				return TSNode{};
			}

			static TSNode FunctionDeclarator(TSNode node)
			{
				TSNode declarator = Field(node, "declarator");
				for (int depth = 0; !ts_node_is_null(declarator) && depth < kMaxUnwrap; ++depth)
				{
					const std::string_view type = ts_node_type(declarator);
					if (type == "function_declarator")
						return declarator;
					if (kDeclaratorWrappers.count(type) == 0)
						break;
					declarator = InnerDeclarator(declarator);
				}
				return TSNode{};
			}

			static TSNode DeclaratorName(TSNode declarator)
			{
				TSNode inner = Field(declarator, "declarator");
				for (int depth = 0; !ts_node_is_null(inner) && depth < kMaxUnwrap; ++depth)
				{
					if (kNameNodes.count(ts_node_type(inner)) > 0)
						return inner;
					inner = InnerDeclarator(inner);
				}
				return TSNode{};
			}

			// "*p", "&r", "p[3]" and "p = x" down to the identifier.
			static TSNode DeclaredName(TSNode node)
			{
				for (int depth = 0; !ts_node_is_null(node) && depth < kMaxUnwrap; ++depth)
				{
					const std::string_view type = ts_node_type(node);
					if (type == "identifier" || type == "field_identifier")
						return node;
					if (kDeclaratorWrappers.count(type) == 0)
						break;
					node = InnerDeclarator(node);
				}
				return TSNode{};
			}

			void OnInclude(TSNode node)
			{
				const TSNode path = Field(node, "path");
				if (ts_node_is_null(path))
					return;
				const std::string_view raw = Trim(TextView(path));
				std::string_view target = raw;
				while (!target.empty() && (target.front() == '<' || target.front() == '"'))
					target.remove_prefix(1);
				target = TrimEnd(target, ">\"");
				out.includes.push_back({ std::string(target), StartsWith(raw, "<"), Line(node) });
			}

			void OnClass(TSNode node, const std::vector<std::string>& scope, bool isClass)
			{
				const TSNode nameNode = Field(node, "name");
				if (ts_node_is_null(nameNode))
					return;   // anonymous; nothing can refer to it
				const std::string name = CleanSymbolName(TextView(nameNode));
				const std::string qualifiedName = Join(scope, name);
				const uint32_t count = ts_node_named_child_count(node);
				for (uint32_t index = 0; index < count; ++index)
				{
					const TSNode child = ts_node_named_child(node, index);
					if (std::string_view(ts_node_type(child)) == "base_class_clause")
						CollectTypes(child, qualifiedName);
				}
				out.symbols.push_back({ isClass ? SymbolKind::Class : SymbolKind::Struct, name, qualifiedName, Span(node), "",
					Join(scope), !ts_node_is_null(Field(node, "body")) });
				for (uint32_t index = 0; index < count; ++index)
				{
					const TSNode clause = ts_node_named_child(node, index);
					if (std::string_view(ts_node_type(clause)) != "base_class_clause")
						continue;
					const uint32_t bases = ts_node_named_child_count(clause);
					for (uint32_t base = 0; base < bases; ++base)
					{
						const TSNode baseNode = ts_node_named_child(clause, base);
						if (kNameNodes.count(ts_node_type(baseNode)) > 0)
							out.inherits.push_back({ qualifiedName, Text(baseNode), "public", Line(clause) });
					}
				}
			}

			// The declaration as written, from the return type (with a const in front of it) to the end of the
			// parameter list and its qualifiers, so references, pointers and const stay: "const char* Log::Name() const".
			// Macros and attributes in front (export macros, __declspec) stay out, so the first '(' opens the parameters.
			std::string WrittenSignature(TSNode node, TSNode returnType, TSNode declarator) const
			{
				const uint32_t typeStart = ts_node_is_null(returnType) ? ts_node_start_byte(declarator) : ts_node_start_byte(returnType);
				uint32_t start = typeStart;
				const uint32_t count = ts_node_named_child_count(node);
				for (uint32_t index = 0; index < count; ++index)
				{
					const TSNode child = ts_node_named_child(node, index);
					if (ts_node_start_byte(child) >= typeStart)
						break;
					if (std::string_view(ts_node_type(child)) == "type_qualifier")
					{
						start = ts_node_start_byte(child);
						break;
					}
				}
				const std::string_view written = source.substr(start, ts_node_end_byte(declarator) - start);
				std::string signature;
				for (const char character : written)
				{
					const bool space = std::isspace(static_cast<unsigned char>(character)) != 0;
					if (!space)
						signature += character;
					else if (!signature.empty() && signature.back() != ' ')
						signature += ' ';   // a parameter list over several lines becomes one line
				}
				return (signature.substr(0, 300));
			}

			std::string OnFunction(TSNode node, const std::vector<std::string>& scope, bool isDefinition)
			{
				const TSNode declarator = FunctionDeclarator(node);
				if (ts_node_is_null(declarator))
					return std::string();
				const TSNode nameNode = DeclaratorName(declarator);
				if (ts_node_is_null(nameNode))
					return std::string();
				const TSNode parameters = Field(declarator, "parameters");
				const TSNode returnType = Field(node, "type");
				const std::string macroName = MacroFunctionName(CleanSymbolName(TextView(nameNode)), returnType, parameters);
				const std::string written = macroName.empty() ? CleanSymbolName(TextView(nameNode)) : macroName;
				const std::string qualifiedName = Join(scope, written);
				// Inside a class body, or defined as Class::name; a function in a namespace stays a function.
				const bool isMethod = macroName.empty() && (written.find("::") != std::string::npos || classScopes.count(Join(scope)) > 0);
				const std::string typesBelongTo = isDefinition ? qualifiedName : std::string();
				CollectTypes(returnType, typesBelongTo);
				CollectTypes(parameters, typesBelongTo);
				if (isDefinition && macroName.empty())
					AddParameters(parameters, qualifiedName);
				std::string signature = isDefinition ? std::string(TextView(node).substr(0, 300)) : Text(node);
				if (!ts_node_is_null(parameters))
					signature = macroName.empty() ? WrittenSignature(node, returnType, declarator) : written;
				const std::size_t lastScope = macroName.empty() ? written.rfind("::") : std::string::npos;
				out.symbols.push_back({ isMethod ? SymbolKind::Method : SymbolKind::Function,
					lastScope == std::string::npos ? written : written.substr(lastScope + 2), qualifiedName, Span(node),
					std::string(Trim(signature)), Join(scope), isDefinition });
				return qualifiedName;
			}

			void OnCall(TSNode node, const std::string& enclosingFunction)
			{
				const TSNode function = Field(node, "function");
				if (ts_node_is_null(function))
					return;
				const std::string_view type = ts_node_type(function);
				std::string callee;
				std::string receiver;
				if (type == "field_expression")
				{
					const TSNode field = Field(function, "field");
					if (ts_node_is_null(field))
						return;
					const TSNode argument = Field(function, "argument");
					receiver = ts_node_is_null(argument) ? std::string() : Text(argument);
					callee = Text(field);
				}
				else if (kNameNodes.count(type) > 0 || type == "template_function")
					callee = WithoutTemplateArguments(TextView(function));   // GetAll<Axis>() calls GetAll
				else
					return;
				const TSNode arguments = Field(node, "arguments");
				const int argumentCount = ts_node_is_null(arguments) ? -1 : static_cast<int>(ts_node_named_child_count(arguments));
				std::string argumentNames;
				// A function handed over as an argument: CREATE_THREAD(WorkerThread), std::thread(&Axis::Run, this).
				for (int index = 0; index < argumentCount; ++index)
				{
					if (index > 0)
						argumentNames += ',';
					TSNode argument = ts_node_named_child(arguments, static_cast<uint32_t>(index));
					if (std::string_view(ts_node_type(argument)) == "pointer_expression")
						argument = Field(argument, "argument");
					const std::string_view argumentType = ts_node_is_null(argument) ? std::string_view() : ts_node_type(argument);
					if (argumentType != "identifier" && argumentType != "qualified_identifier")
						continue;
					const std::string name = Text(argument);
					if (!enclosingFunction.empty() && locals[enclosingFunction].count(name) == 0)
						out.passedFunctions.push_back({ name, enclosingFunction, Line(argument) });
					else if (argumentType == "identifier")
						argumentNames += name;   // a local or parameter: its declared type can pick an overload
				}
				out.callSites.push_back({ callee, enclosingFunction, Line(node), receiver, argumentCount,
					argumentNames.find_first_not_of(',') == std::string::npos ? std::string() : argumentNames });
			}

			// Types named in a declaration, a signature or a base clause; not every identifier in the file.
			void CollectTypes(TSNode node, const std::string& enclosingFunction)
			{
				if (ts_node_is_null(node))
					return;
				std::vector<TSNode> stack = { node };
				for (int seen = 0; !stack.empty() && seen < kMaxTypeNodes; ++seen)
				{
					const TSNode current = stack.back();
					stack.pop_back();
					const std::string_view type = ts_node_type(current);
					if (type == "type_identifier" || type == "qualified_identifier")
					{
						std::string text = Text(current);
						if (!text.empty())
							out.references.push_back({ std::move(text), enclosingFunction, Line(current) });
						if (type == "type_identifier")
							continue;
					}
					const uint32_t count = ts_node_named_child_count(current);
					for (uint32_t index = 0; index < count; ++index)
						stack.push_back(ts_node_named_child(current, index));
				}
			}

			// Parameters work like locals: in "void Start(Axis& axis) { axis.Home(); }" the type of axis names the class.
			void AddParameters(TSNode parameters, const std::string& function)
			{
				if (ts_node_is_null(parameters))
					return;
				const uint32_t count = ts_node_named_child_count(parameters);
				for (uint32_t index = 0; index < count; ++index)
				{
					const TSNode parameter = ts_node_named_child(parameters, index);
					if (std::string_view(ts_node_type(parameter)) != "parameter_declaration")
						continue;
					const TSNode typeNode = Field(parameter, "type");
					const TSNode name = DeclaredName(Field(parameter, "declarator"));
					if (ts_node_is_null(typeNode) || ts_node_is_null(name))
						continue;
					locals[function].insert(Text(name));
					const std::string typeName = CleanType(TextView(typeNode));
					if (!typeName.empty())
						out.variables.push_back({ Text(name), typeName, function, false, Line(parameter) });
				}
			}

			void OnLocalObject(TSNode node, TSNode declarator, const std::string& enclosingFunction)
			{
				const TSNode typeNode = Field(node, "type");
				const TSNode name = DeclaratorName(declarator);
				if (ts_node_is_null(typeNode) || ts_node_is_null(name))
					return;
				CollectTypes(typeNode, enclosingFunction);
				locals[enclosingFunction].insert(Text(name));
				const std::string typeName = CleanType(TextView(typeNode));
				if (!typeName.empty())
					out.variables.push_back({ Text(name), typeName, enclosingFunction, false, Line(node) });
			}

			// "TEST_F(AxisTest, Homes) { ... }": a macro that makes a function. It has no return type, an
			// upper-case name and bare names as arguments; its whole text names it, so tests read as tests.
			std::string MacroFunctionName(const std::string& written, TSNode returnType, TSNode parameters) const
			{
				if (!ts_node_is_null(returnType) || ts_node_is_null(parameters) || written.size() < 2)
					return {};
				for (const char character : written)
					if (!std::isupper(static_cast<unsigned char>(character)) && !std::isdigit(static_cast<unsigned char>(character)) && character != '_')
						return {};
				std::string arguments;
				const uint32_t count = ts_node_named_child_count(parameters);
				for (uint32_t index = 0; index < count; ++index)
				{
					const std::string_view argument = Trim(TextView(ts_node_named_child(parameters, index)));
					if (argument.empty() || !IsIdentifier(argument))
						return {};
					arguments += (index == 0 ? "" : ", ") + std::string(argument);
				}
				return count == 0 ? std::string() : written + "(" + arguments + ")";
			}

			void OnVariable(TSNode node, const std::vector<std::string>& scope, const std::string& enclosingFunction, bool isMember)
			{
				const TSNode typeNode = Field(node, "type");
				if (ts_node_is_null(typeNode))
					return;
				CollectTypes(typeNode, enclosingFunction);
				const std::string written = CleanType(TextView(typeNode));
				const bool deduced = IsAuto(TextView(typeNode));
				// A member belongs to the class body we are in, a local to its function, anything else to its namespace
				// ("PlotBuffer simulationPlot;" in an anonymous namespace). "Foo *a, *b;" declares two.
				const std::string owner = isMember ? Join(scope) : !enclosingFunction.empty() ? enclosingFunction : NamespaceKey(scope);
				const uint32_t count = ts_node_named_child_count(node);
				for (uint32_t index = 0; index < count; ++index)
				{
					const TSNode child = ts_node_named_child(node, index);
					if (ts_node_eq(child, typeNode))
						continue;
					const TSNode name = DeclaredName(child);
					if (ts_node_is_null(name))
						continue;
					if (isMember && !owner.empty())   // a data member is a symbol of its own: where it is, what type it has
						out.symbols.push_back({ SymbolKind::Field, Text(name), owner + "::" + Text(name), Span(node),
							OneLine(TrimEnd(TextView(node), "; \t\r\n")), owner, true });
					else if (!isMember && !enclosingFunction.empty())
						locals[enclosingFunction].insert(Text(name));
					// "auto axis = Make();" and "if (const auto* abs = std::get_if<Abs>(&c))": the type comes from the value.
					const TSNode value = std::string_view(ts_node_type(child)) == "init_declarator" ? Field(child, "value") : Field(node, "value");
					const std::string typeName = deduced ? DeducedType(value) : written;
					if (!typeName.empty())
						out.variables.push_back({ Text(name), typeName, owner, isMember, Line(node) });
				}
			}

			// "for (const auto& axis : GetAllAxes())": the loop variable has the element type of the range.
			void OnRangeFor(TSNode node, const std::string& enclosingFunction)
			{
				const TSNode typeNode = Field(node, "type");
				const TSNode name = DeclaredName(Field(node, "declarator"));
				if (ts_node_is_null(typeNode) || ts_node_is_null(name))
					return;
				locals[enclosingFunction].insert(Text(name));
				const std::string typeName = IsAuto(TextView(typeNode)) ? DeducedType(Field(node, "right")) : CleanType(TextView(typeNode));
				if (!typeName.empty())
					out.variables.push_back({ Text(name), typeName, enclosingFunction, false, Line(node) });
			}

			// "Manager::GetAll<Axis>" gives "Manager::GetAll"; nested brackets count.
			static std::string WithoutTemplateArguments(std::string_view text)
			{
				std::string name;
				int depth = 0;
				for (const char character : text)
				{
					if (character == '<')
						++depth;
					else if (character == '>' && depth > 0)
						--depth;
					else if (depth == 0 && !std::isspace(static_cast<unsigned char>(character)))
						name += character;
				}
				return name;
			}

			static bool IsAuto(std::string_view type)
			{
				return CleanType(type).empty() && type.find("auto") != std::string_view::npos;
			}

			// The type a value has, as far as the code says without compiling: "@call:F" for the result of F,
			// "@var:x" for what x holds, or the class of a new or a make_shared. The resolver finishes the job.
			std::string DeducedType(TSNode value) const
			{
				if (ts_node_is_null(value))
					return std::string();
				const std::string_view type = ts_node_type(value);
				if (type == "call_expression")
				{
					const TSNode function = Field(value, "function");
					const std::string_view functionType = ts_node_is_null(function) ? std::string_view() : ts_node_type(function);
					if (functionType == "identifier" || functionType == "qualified_identifier" || functionType == "template_function")
						return ("@call:" + OneLine(TextView(function)));
					return std::string();
				}
				if (type == "new_expression")
					return CleanType(TextView(Field(value, "type")));
				if (type == "identifier" || type == "field_expression")
					return ("@var:" + Text(value));
				return std::string();
			}

			// A member read or written: "cmdTargetPos = x", "this->homed", "status.homed". Calls are not uses
			// (OnCall has them), nor are names of locals and parameters. One entry per function, name and kind.
			void OnMemberUse(TSNode node, bool isField, const std::string& enclosingFunction)
			{
				const TSNode parent = ts_node_parent(node);
				const std::string_view parentType = ts_node_is_null(parent) ? std::string_view() : ts_node_type(parent);
				if (parentType == "call_expression" && ts_node_eq(Field(parent, "function"), node))
					return;   // the function of a call
				std::string name;
				std::string receiver;
				if (isField)
				{
					const TSNode field = Field(node, "field");
					const TSNode argument = Field(node, "argument");
					if (ts_node_is_null(field) || ts_node_is_null(argument))
						return;
					name = Text(field);
					receiver = OneLine(TextView(argument));
					if (receiver == "this" || receiver == "(*this)")
						receiver.clear();
				}
				else
				{
					if (parentType == "field_expression" || parentType.find("declarator") != std::string_view::npos ||
						parentType == "qualified_identifier" || parentType == "parameter_declaration" || parentType == "lambda_capture_specifier")
						return;   // part of a.b (the field_expression has it), a name being declared, or a namespace
					name = Text(node);
					if (locals[enclosingFunction].count(name) > 0)
						return;
				}
				const bool write = IsWritten(node);
				const std::string key = enclosingFunction + '\x1f' + name + '\x1f' + receiver + (write ? "\x1fw" : "\x1fr");
				if (memberUseKeys.insert(key).second)
					out.memberUses.push_back({ name, enclosingFunction, Line(node), receiver, write });
			}

			// Assigned to, or changed by ++ and --.
			static bool IsWritten(TSNode node)
			{
				const TSNode parent = ts_node_parent(node);
				if (ts_node_is_null(parent))
					return false;
				const std::string_view type = ts_node_type(parent);
				if (type == "assignment_expression")
					return ts_node_eq(Field(parent, "left"), node);
				return type == "update_expression";
			}

			static std::string NamespaceKey(const std::vector<std::string>& scope)
			{
				return scope.empty() ? std::string(kGlobalScope) : Join(scope);
			}

			static std::string OneLine(std::string_view text)
			{
				std::string line;
				for (const char character : text)
				{
					if (!std::isspace(static_cast<unsigned char>(character)))
						line += character;
					else if (!line.empty() && line.back() != ' ')
						line += ' ';
				}
				return (line.substr(0, 200));
			}

			std::string_view source;
			ParsedFile& out;
			std::set<std::string> classScopes;   // the scopes that are class bodies, as qualified names
			std::unordered_map<std::string, std::unordered_set<std::string>> locals;   // function -> its locals and parameters
			std::unordered_set<std::string> memberUseKeys;
		};

		std::string_view Identifier(std::string_view text, std::size_t& index, bool allowDots)
		{
			const std::size_t start = index;
			while (index < text.size())
			{
				if (IsWordCharacter(text[index]))
					++index;
				else if (index > start && allowDots && (text[index] == '.' || text[index] == ':') && index + 1 < text.size() &&
					(std::isalpha(static_cast<unsigned char>(text[index + 1])) || text[index + 1] == '_' ||
						(text[index] == ':' && text[index + 1] == ':')))
					++index;
				else
					break;
			}
			const std::string_view found = text.substr(start, index - start);
			return IsIdentifier(found.substr(0, found.find_first_of(".:"))) ? found : std::string_view();
		}

		void SkipSpaces(std::string_view text, std::size_t& index)
		{
			while (index < text.size() && (text[index] == ' ' || text[index] == '\t'))
				++index;
		}

		bool Keyword(std::string_view text, std::size_t& index, std::string_view word)
		{
			if (text.substr(index, word.size()) != word || (index + word.size() < text.size() && IsWordCharacter(text[index + word.size()])))
				return false;
			index += word.size();
			return true;
		}

		struct LineMatch
		{
			SymbolKind kind = SymbolKind::Macro;
			std::string_view name;
			std::size_t end = 0;   // where the matched text ends in the line
		};

		// "#define NAME"
		std::optional<LineMatch> MatchMacro(std::string_view line, std::size_t index)
		{
			if (index >= line.size() || line[index] != '#')
				return std::nullopt;
			SkipSpaces(line, ++index);
			if (!Keyword(line, index, "define"))
				return std::nullopt;
			SkipSpaces(line, index);
			const std::string_view name = Identifier(line, index, false);
			if (name.empty())
				return std::nullopt;
			return LineMatch{ SymbolKind::Macro, name, index };
		}

		// "export module a.b;" or "module a.b;"
		std::optional<LineMatch> MatchModule(std::string_view line, std::size_t index)
		{
			if (Keyword(line, index, "export"))
				SkipSpaces(line, index);
			if (!Keyword(line, index, "module"))
				return std::nullopt;
			SkipSpaces(line, index);
			const std::string_view name = Identifier(line, index, true);
			SkipSpaces(line, index);
			if (name.empty() || index >= line.size() || line[index] != ';')
				return std::nullopt;
			return LineMatch{ SymbolKind::Module, name, index + 1 };
		}

		// "concept Name =", also after "template <...>" on the same line
		std::optional<LineMatch> MatchConcept(std::string_view line, std::size_t index)
		{
			if (std::size_t afterTemplate = index; Keyword(line, afterTemplate, "template"))
			{
				const std::size_t conceptAt = line.find("concept", afterTemplate);
				if (conceptAt == std::string_view::npos)
					return std::nullopt;
				index = conceptAt;
			}
			if (!Keyword(line, index, "concept"))
				return std::nullopt;
			SkipSpaces(line, index);
			const std::string_view name = Identifier(line, index, false);
			SkipSpaces(line, index);
			if (name.empty() || index >= line.size() || line[index] != '=')
				return std::nullopt;
			return LineMatch{ SymbolKind::Concept, name, index + 1 };
		}

		// Modules, concepts and macros, which the grammar does not give as ordinary nodes.
		void AddModulesConceptsAndMacros(std::string_view text, ParsedFile& out)
		{
			std::set<std::tuple<SymbolKind, std::string, int>> existing;
			for (const SymbolInfo& symbol : out.symbols)
				existing.insert({ symbol.kind, symbol.qualifiedName, symbol.span.startLine });
			int lineNumber = 0;
			for (std::size_t lineStart = 0; lineStart <= text.size(); ++lineNumber)
			{
				const std::size_t lineEnd = (std::min)(text.find('\n', lineStart), text.size());
				const std::string_view line = text.substr(lineStart, lineEnd - lineStart);
				lineStart = lineEnd + 1;
				std::size_t indent = 0;
				SkipSpaces(line, indent);
				std::optional<LineMatch> match = MatchMacro(line, indent);
				if (!match)
					match = MatchModule(line, indent);
				if (!match)
					match = MatchConcept(line, indent);
				if (!match || existing.count({ match->kind, std::string(match->name), lineNumber + 1 }) > 0)
					continue;
				SymbolInfo symbol;
				symbol.kind = match->kind;
				symbol.name = std::string(match->name);
				symbol.qualifiedName = symbol.name;
				symbol.span = { lineNumber + 1, 0, lineNumber + 1, static_cast<int>(match->end) };
				symbol.signature = std::string(Trim(line.substr(0, match->end)));
				out.symbols.push_back(std::move(symbol));
			}
		}

		// tree-sitter's module recovery can drop the "export namespace x { }" wrapper while keeping
		// what is inside. The braces still say where each namespace is, so qualify by line.
		void RecoverNamespaceScopes(std::string_view text, ParsedFile& out)
		{
			struct Range { std::size_t opening; std::size_t closing; int startLine; int endLine; std::string name; };
			std::vector<Range> ranges;
			for (std::size_t found = text.find("namespace"); found != std::string_view::npos; found = text.find("namespace", found + 1))
			{
				if (found > 0 && IsWordCharacter(text[found - 1]))
					continue;
				std::size_t index = found + 9;
				const std::size_t afterKeyword = index;
				while (index < text.size() && std::isspace(static_cast<unsigned char>(text[index])))
					++index;
				if (index == afterKeyword)
					continue;
				const std::string_view name = Identifier(text, index, true);
				if (name.empty() || name.find('.') != std::string_view::npos)
					continue;
				while (index < text.size() && std::isspace(static_cast<unsigned char>(text[index])))
					++index;
				if (index >= text.size() || text[index] != '{')
					continue;
				const std::size_t closing = MatchingBrace(text, index);
				if (closing == std::string_view::npos)
					continue;
				std::string qualifiedName(name);
				for (auto parent = ranges.rbegin(); parent != ranges.rend(); ++parent)
				{
					if (parent->opening < index && index < parent->closing)
					{
						if (name.find("::") == std::string_view::npos)
							qualifiedName = parent->name + "::" + qualifiedName;
						break;
					}
				}
				ranges.push_back({ index, closing, LineOf(text, index), LineOf(text, closing), std::move(qualifiedName) });
			}
			if (ranges.empty())
				return;
			const auto namespaceFor = [&](int line) -> std::string
			{
				std::string found;
				for (const Range& range : ranges)
					if (range.startLine <= line && line <= range.endLine)
						found = range.name;
				return found;
			};
			// Prepends only the outer part the name lacks: in "motion::detail", "detail::Clamp" gets "motion::".
			const auto qualify = [](std::string& name, const std::string& space)
			{
				if (name.empty() || space.empty())
					return;
				std::size_t start = 0;
				for (;;)
				{
					const std::string inner = space.substr(start);
					if (name == inner || StartsWith(name, inner + "::"))
					{
						name = space.substr(0, start) + name;   // adds nothing when the whole namespace is there
						return;
					}
					const std::size_t next = space.find("::", start);
					if (next == std::string::npos)
						break;
					start = next + 2;
				}
				name = space + "::" + name;
			};
			for (SymbolInfo& symbol : out.symbols)
			{
				if (symbol.kind == SymbolKind::Module || symbol.kind == SymbolKind::Macro)
					continue;
				const std::string space = namespaceFor(symbol.span.startLine);
				qualify(symbol.qualifiedName, space);
				qualify(symbol.parentQualifiedName, space);
			}
			for (CallSite& call : out.callSites)
				qualify(call.enclosingQualifiedName, namespaceFor(call.line));
			for (Inheritance& inheritance : out.inherits)
				qualify(inheritance.derivedQualifiedName, namespaceFor(inheritance.line));
			for (VariableInfo& variable : out.variables)
				qualify(variable.scopeQualifiedName, namespaceFor(variable.line));
			for (TypeReference& reference : out.references)
				qualify(reference.enclosingQualifiedName, namespaceFor(reference.line));
		}
	}

	CppParser::CppParser()
		: parser(ts_parser_new())
	{
		ts_parser_set_language(parser, tree_sitter_cpp());
	}

	CppParser::~CppParser()
	{
		ts_parser_delete(parser);
	}

	bool CppParser::Supports(Language language)
	{
		return language == Language::C || language == Language::Cpp || language == Language::Header;
	}

	namespace
	{
		bool IsIdentifierCharacter(char character)
		{
			return std::isalnum(static_cast<unsigned char>(character)) || character == '_';
		}

		// Macros that wrap a whole declaration and expand to it, as llama.h and ggml.h define them:
		//   #define DEPRECATED(func, hint) func __attribute__((deprecated(hint)))
		// Names with DEPRECATED count too, because such a macro is often defined in another header.
		std::unordered_set<std::string> DeclarationWrappers(std::string_view source)
		{
			std::unordered_set<std::string> wrappers;
			std::size_t from = 0;
			while ((from = source.find("define", from)) != std::string_view::npos)
			{
				const std::size_t lineStart = source.rfind('\n', from) == std::string_view::npos ? 0 : source.rfind('\n', from) + 1;
				std::size_t at = from + 6;
				from = at;
				if (source.substr(lineStart, from - 6 - lineStart).find('#') == std::string_view::npos)
					continue;
				auto skipBlanks = [&] { while (at < source.size() && (source[at] == ' ' || source[at] == '\t')) ++at; };
				auto word = [&] { const std::size_t start = at; while (at < source.size() && IsIdentifierCharacter(source[at])) ++at; return source.substr(start, at - start); };
				skipBlanks();
				const std::string_view name = word();
				if (name.empty() || at >= source.size() || source[at] != '(')
					continue;
				++at;
				skipBlanks();
				const std::string_view first = word();
				skipBlanks();
				if (first.empty() || at >= source.size() || source[at] != ',')
					continue;
				const std::size_t close = source.find(')', at);
				if (close == std::string_view::npos)
					continue;
				at = close + 1;
				skipBlanks();
				if (word() == first)
					wrappers.emplace(name);
			}
			return wrappers;
		}

		// DEPRECATED(LLAMA_API int f(int x), "use g") becomes the declaration alone, with the wrapper blanked
		// out so every line and column stays where it was. Without this, tree-sitter loses the declaration
		// and everything after it in the enclosing extern "C" block. Nothing when there is nothing to unwrap.
		std::optional<std::string> UnwrapDeclarationMacros(std::string_view source)
		{
			std::unordered_set<std::string> wrappers = DeclarationWrappers(source);
			std::optional<std::string> unwrapped;
			std::size_t from = 0;
			while ((from = source.find('(', from)) != std::string_view::npos)
			{
				const std::size_t open = from++;
				std::size_t nameStart = open;
				while (nameStart > 0 && IsIdentifierCharacter(source[nameStart - 1]))
					--nameStart;
				const std::string name(source.substr(nameStart, open - nameStart));
				if (name.empty() || (wrappers.count(name) == 0 && name.find("DEPRECATED") == std::string::npos))
					continue;
				const std::size_t lineStart = source.rfind('\n', nameStart) == std::string_view::npos ? 0 : source.rfind('\n', nameStart) + 1;
				if (source.substr(lineStart, nameStart - lineStart).find('#') != std::string_view::npos)
					continue;   // the #define itself
				int depth = 0;
				std::size_t comma = std::string_view::npos;
				std::size_t close = std::string_view::npos;
				bool nestedCall = false;
				for (std::size_t at = open; at < source.size() && close == std::string_view::npos; ++at)
				{
					const char character = source[at];
					if (character == '"' || character == '\'')
					{
						for (++at; at < source.size() && source[at] != character; ++at)
							if (source[at] == '\\')
								++at;
					}
					else if (character == '(')
					{
						nestedCall = nestedCall || (depth == 1 && comma == std::string_view::npos);
						++depth;
					}
					else if (character == ')' && --depth == 0)
						close = at;
					else if (character == ',' && depth == 1 && comma == std::string_view::npos)
						comma = at;
				}
				if (!nestedCall || comma == std::string_view::npos || close == std::string_view::npos)
					continue;   // only a wrapped declaration has a parameter list in its first argument
				if (!unwrapped)
					unwrapped.emplace(source);
				for (std::size_t at = nameStart; at <= open; ++at)
					(*unwrapped)[at] = ' ';
				for (std::size_t at = comma; at <= close; ++at)
					if ((*unwrapped)[at] != '\n')
						(*unwrapped)[at] = ' ';
				from = open + 1;
			}
			return unwrapped;
		}
	}

	ParsedFile CppParser::Parse(const std::string& relPath, std::string_view original, Language language)
	{
		const std::optional<std::string> unwrapped = UnwrapDeclarationMacros(original);
		const std::string_view source = unwrapped ? std::string_view(*unwrapped) : original;
		ParsedFile out;
		out.relPath = relPath;
		out.language = language;
		out.backend = kBackend;
		out.parserVersion = kVersion;
		const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
			ts_parser_parse_string(parser, nullptr, source.data(), static_cast<uint32_t>(source.size())), ts_tree_delete);
		if (!tree)
		{
			out.diagnostics.push_back({ 0, "parse failed" });
			return out;
		}
		const TSNode root = ts_tree_root_node(tree.get());
		Walker walker(source, out);
		walker.Visit(root, {}, std::string());
		AddModulesConceptsAndMacros(source, out);
		RecoverNamespaceScopes(source, out);
		if (ts_node_has_error(root))
			out.diagnostics.push_back({ 0, walker.DescribeErrors(root) });
		return out;
	}
}

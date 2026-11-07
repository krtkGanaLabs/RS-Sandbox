#include "RedSquirrelSyntaxSpans.h"

#include <cctype>
#include <memory>

#include <tree_sitter/api.h>

extern "C" const TSLanguage* tree_sitter_cpp();

namespace redsquirrel
{
	namespace
	{
		bool IsWord(std::string_view text)
		{
			if (text.empty())
				return false;
			const unsigned char first = static_cast<unsigned char>(text.front());
			if (!std::isalpha(first) && first != '#' && first != '_')
				return false;
			for (const char character : text)
				if (!std::isalnum(static_cast<unsigned char>(character)) && character != '_' && character != '#')
					return false;
			return true;
		}

		// The kind of a node, or empty when it is not coloured. Strings and comments are taken whole.
		std::string KindOf(TSNode node, std::string_view source)
		{
			const std::string_view type = ts_node_type(node);
			if (type == "comment")
				return "comment";
			if (type == "string_literal" || type == "raw_string_literal" || type == "char_literal" || type == "system_lib_string"
				|| type == "concatenated_string")
				return "string";
			if (type == "number_literal")
				return "number";
			if (type == "primitive_type" || type == "type_identifier" || type == "sized_type_specifier" || type == "auto")
				return "type";
			if (!ts_node_is_named(node))
			{
				const std::string_view text = source.substr(ts_node_start_byte(node), ts_node_end_byte(node) - ts_node_start_byte(node));
				return IsWord(text) ? "keyword" : std::string();
			}
			if (type == "identifier" || type == "field_identifier")
			{
				const TSNode parent = ts_node_parent(node);
				if (ts_node_is_null(parent))
					return {};
				const std::string_view parentType = ts_node_type(parent);
				if ((parentType == "function_declarator" || parentType == "call_expression")
					&& ts_node_eq(ts_node_named_child(parent, 0), node))
					return "function";
				if (parentType == "field_expression")
				{
					const TSNode grandParent = ts_node_parent(parent);
					if (!ts_node_is_null(grandParent) && std::string_view(ts_node_type(grandParent)) == "call_expression")
						return "function";
				}
			}
			return {};
		}

		struct SpanCollector
		{
			std::string_view source;
			std::vector<int> lineLengths;
			std::vector<std::vector<SyntaxSpan>> lines;

			void Add(TSNode node, const std::string& kind)
			{
				const TSPoint start = ts_node_start_point(node);
				const TSPoint end = ts_node_end_point(node);
				for (uint32_t row = start.row; row <= end.row && row < lines.size(); ++row)
				{
					const int begin = row == start.row ? static_cast<int>(start.column) : 0;
					const int stop = row == end.row ? static_cast<int>(end.column) : lineLengths[row];
					if (stop > begin)
						lines[row].push_back({ begin, stop, kind });
				}
			}

			void Visit(TSNode node)
			{
				const std::string kind = KindOf(node, source);
				if (!kind.empty() && (kind == "string" || kind == "comment" || ts_node_child_count(node) == 0))
				{
					Add(node, kind);
					return;   // the whole string or comment, not its parts
				}
				const uint32_t count = ts_node_child_count(node);
				for (uint32_t index = 0; index < count; ++index)
					Visit(ts_node_child(node, index));
			}
		};
	}

	std::vector<std::vector<SyntaxSpan>> CppSyntaxSpans(std::string_view source)
	{
		SpanCollector collector{ source, {}, {} };
		std::size_t start = 0;
		while (start <= source.size())
		{
			const std::size_t end = source.find('\n', start);
			const std::size_t stop = end == std::string_view::npos ? source.size() : end;
			std::size_t length = stop - start;
			if (length > 0 && source[start + length - 1] == '\r')
				--length;
			collector.lineLengths.push_back(static_cast<int>(length));
			if (end == std::string_view::npos)
				break;
			start = end + 1;
		}
		collector.lines.resize(collector.lineLengths.size());

		const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(), &ts_parser_delete);
		ts_parser_set_language(parser.get(), tree_sitter_cpp());
		const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
			ts_parser_parse_string(parser.get(), nullptr, source.data(), static_cast<uint32_t>(source.size())), &ts_tree_delete);
		if (tree)
			collector.Visit(ts_tree_root_node(tree.get()));
		return std::move(collector.lines);
	}
}

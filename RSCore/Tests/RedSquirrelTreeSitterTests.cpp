#include <gtest/gtest.h>

#include <memory>
#include <string>

#include <tree_sitter/api.h>

extern "C" const TSLanguage* tree_sitter_cpp();

TEST(RedSquirrelTreeSitter, TheVendoredGrammarParsesCpp)
{
	const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(), ts_parser_delete);
	ASSERT_TRUE(ts_parser_set_language(parser.get(), tree_sitter_cpp()));
	const std::string source = "namespace motion { class Axis { public: void Home(); }; }\n";
	const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
		ts_parser_parse_string(parser.get(), nullptr, source.data(), static_cast<uint32_t>(source.size())), ts_tree_delete);
	const TSNode root = ts_tree_root_node(tree.get());
	EXPECT_EQ(std::string(ts_node_type(root)), "translation_unit");
	EXPECT_FALSE(ts_node_has_error(root));
	EXPECT_EQ(std::string(ts_node_type(ts_node_named_child(root, 0))), "namespace_definition");
}

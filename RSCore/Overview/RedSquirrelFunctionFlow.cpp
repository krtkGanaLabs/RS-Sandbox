#include "RedSquirrelFunctionFlow.h"

#include <tuple>

#include <set>

#include <map>

#include <memory>
#include <utility>

#include <tree_sitter/api.h>

extern "C" const TSLanguage* tree_sitter_cpp();

namespace redsquirrel
{
	namespace
	{
		using Pending = std::vector<std::pair<std::string, std::string>>;   // box and the label of the line leaving it

		std::string_view Type(TSNode node)
		{
			return ts_node_type(node);
		}

		TSNode Field(TSNode node, const char* name)
		{
			return ts_node_child_by_field_name(node, name, static_cast<uint32_t>(std::char_traits<char>::length(name)));
		}

		class Builder
		{
		public:
			Builder(std::string_view code, int firstLine, int maxSteps) : code(code), firstLine(firstLine), maxSteps(maxSteps) {}

			FunctionFlow Build(TSNode function)
			{
				const TSNode body = Field(function, "body");
				Pending pending = { { Add("start", Header(function), function, 0), "" } };
				pending = Statements(ts_node_is_null(body) ? function : body, 0, pending);
				const std::string end = Add("end", "end", function, 0);
				Connect(pending, end);
				for (const std::string& returned : returns)
					flow.links.push_back({ returned, end, "", false });
				return std::move(flow);
			}

		private:
			struct Loop
			{
				std::string id;
				Pending breaks;
			};

			std::string Text(TSNode node) const
			{
				return std::string(code.substr(ts_node_start_byte(node), ts_node_end_byte(node) - ts_node_start_byte(node)));
			}

			// The first line of a piece of code, with its spaces folded, short enough for a box.
			static std::string FirstLine(std::string_view text)
			{
				std::string line;
				bool space = false;
				for (const char character : text.substr(0, text.find('\n')))
				{
					if (character == ' ' || character == '\t' || character == '\r')
					{
						space = !line.empty();
						continue;
					}
					if (space)
						line += ' ';
					space = false;
					line += character;
				}
				if (line.size() > 64)
					line = line.substr(0, 61) + "...";
				return line;
			}

			// "if (ready)", "for (int i = 0; i < n; ++i)": the part before the body.
			std::string Header(TSNode node) const
			{
				const TSNode body = Field(node, "body");
				const TSNode consequence = Field(node, "consequence");
				const TSNode stop = !ts_node_is_null(body) ? body : consequence;
				const uint32_t end = ts_node_is_null(stop) ? ts_node_end_byte(node) : ts_node_start_byte(stop);
				return FirstLine(code.substr(ts_node_start_byte(node), end - ts_node_start_byte(node)));
			}

			std::string Add(const std::string& kind, const std::string& text, TSNode at, int column)
			{
				const std::string id = "s" + std::to_string(flow.steps.size());
				flow.steps.push_back({ id, kind, text, firstLine + static_cast<int>(ts_node_start_point(at).row), column,
					static_cast<int>(flow.steps.size()) });
				return id;
			}

			void Connect(const Pending& pending, const std::string& to, bool back = false)
			{
				for (const auto& [from, label] : pending)
					flow.links.push_back({ from, to, label, back });
			}

			bool Full()
			{
				if (static_cast<int>(flow.steps.size()) < maxSteps)
					return false;
				flow.cut = true;
				return true;
			}

			// A statement or a block of them; returns the lines left open at its end.
			Pending Statements(TSNode node, int column, Pending pending)
			{
				if (Type(node) != "compound_statement" && Type(node) != "translation_unit")
					return Statement(node, column, std::move(pending));
				std::string runId;   // the open box of plain statements
				int runCount = 0;
				const uint32_t count = ts_node_named_child_count(node);
				for (uint32_t index = 0; index < count && !Full(); ++index)
				{
					const TSNode child = ts_node_named_child(node, index);
					if (Type(child) == "comment")
						continue;
					if (IsPlain(child))
					{
						if (runId.empty() || pending.size() != 1 || pending.front().first != runId)
						{
							runId = Add("step", FirstLine(Text(child)), child, column);
							Connect(pending, runId);
							pending = { { runId, "" } };
							runCount = 1;
						}
						else if (++runCount == 2)
							flow.steps.back().text += "  (+ more)";
						continue;
					}
					runId.clear();
					pending = Statement(child, column, std::move(pending));
				}
				return pending;
			}

			static bool IsPlain(TSNode node)
			{
				const std::string_view type = Type(node);
				return type == "expression_statement" || type == "declaration" || type == "using_declaration" || type == "alias_declaration"
					|| type == "type_definition" || type == "static_assert_declaration";
			}

			Pending Statement(TSNode node, int column, Pending pending)
			{
				const std::string_view type = Type(node);
				if (type == "compound_statement")
					return Statements(node, column, std::move(pending));
				if (type == "if_statement")
				{
					const std::string decision = Add("decision", Header(node), node, column);
					Connect(pending, decision);
					Pending exits = Statements(Field(node, "consequence"), column, { { decision, "yes" } });
					const TSNode alternative = Field(node, "alternative");
					if (ts_node_is_null(alternative))
						exits.push_back({ decision, "no" });
					else
					{
						const TSNode otherwise = ts_node_named_child_count(alternative) > 0 ? ts_node_named_child(alternative, 0) : alternative;
						const Pending elseExits = Statements(otherwise, column + 1, { { decision, "no" } });
						exits.insert(exits.end(), elseExits.begin(), elseExits.end());
					}
					return exits;
				}
				if (type == "for_statement" || type == "while_statement" || type == "for_range_loop")
				{
					const std::string loop = Add("loop", Header(node), node, column);
					Connect(pending, loop);
					loops.push_back({ loop, {} });
					const Pending bodyExits = Statements(Field(node, "body"), column, { { loop, "each" } });
					Connect(bodyExits, loop, true);
					Pending exits = std::move(loops.back().breaks);
					loops.pop_back();
					exits.push_back({ loop, "done" });
					return exits;
				}
				if (type == "do_statement")
				{
					loops.push_back({ std::string(), {} });
					const std::size_t first = flow.steps.size();
					const Pending bodyExits = Statements(Field(node, "body"), column, std::move(pending));
					const TSNode condition = Field(node, "condition");
					const std::string check = Add("decision", "while " + FirstLine(ts_node_is_null(condition) ? std::string() : Text(condition)), node, column);
					Connect(bodyExits, check);
					if (first < flow.steps.size() - 1)
						flow.links.push_back({ check, flow.steps[first].id, "repeat", true });
					Pending exits = std::move(loops.back().breaks);
					loops.pop_back();
					exits.push_back({ check, "done" });
					return exits;
				}
				if (type == "switch_statement")
				{
					const std::string decision = Add("decision", Header(node), node, column);
					Connect(pending, decision);
					loops.push_back({ std::string(), {} });   // break leaves the switch
					Pending exits;
					Pending fallThrough;
					int branch = 0;
					const TSNode body = Field(node, "body");
					const uint32_t count = ts_node_is_null(body) ? 0 : ts_node_named_child_count(body);
					for (uint32_t index = 0; index < count && !Full(); ++index)
					{
						const TSNode label = ts_node_named_child(body, index);
						if (Type(label) != "case_statement")
							continue;
						const TSNode value = Field(label, "value");
						Pending entry = { { decision, ts_node_is_null(value) ? std::string("default") : "case " + FirstLine(Text(value)) } };
						entry.insert(entry.end(), fallThrough.begin(), fallThrough.end());
						Pending open = std::move(entry);
						const uint32_t parts = ts_node_named_child_count(label);
						for (uint32_t part = 0; part < parts && !Full(); ++part)
						{
							const TSNode statement = ts_node_named_child(label, part);
							if (!ts_node_is_null(value) && ts_node_eq(statement, value))
								continue;
							open = Statement(statement, column + (branch > 0 ? 1 : 0), std::move(open));
						}
						fallThrough = std::move(open);
						++branch;
					}
					exits = std::move(loops.back().breaks);
					loops.pop_back();
					exits.insert(exits.end(), fallThrough.begin(), fallThrough.end());
					return exits;
				}
				if (type == "try_statement")
				{
					Pending exits = Statements(Field(node, "body"), column, std::move(pending));
					const std::string tried = flow.steps.empty() ? std::string() : flow.steps.back().id;
					const uint32_t count = ts_node_named_child_count(node);
					for (uint32_t index = 0; index < count; ++index)
					{
						const TSNode handler = ts_node_named_child(node, index);
						if (Type(handler) != "catch_clause")
							continue;
						const std::string caught = Add("decision", Header(handler), handler, column + 1);
						if (!tried.empty())
							flow.links.push_back({ tried, caught, "throws", true });
						const Pending handled = Statements(Field(handler, "body"), column + 1, { { caught, "" } });
						exits.insert(exits.end(), handled.begin(), handled.end());
					}
					return exits;
				}
				if (type == "return_statement" || type == "throw_statement")
				{
					const std::string done = Add("return", FirstLine(Text(node)), node, column);
					Connect(pending, done);
					returns.push_back(done);
					return {};
				}
				if (type == "break_statement" || type == "continue_statement")
				{
					const std::string jump = Add("jump", FirstLine(Text(node)), node, column);
					Connect(pending, jump);
					if (!loops.empty())
					{
						if (type == "break_statement")
							loops.back().breaks.push_back({ jump, "" });
						else
						{
							for (auto loop = loops.rbegin(); loop != loops.rend(); ++loop)   // the innermost real loop
								if (!loop->id.empty())
								{
									flow.links.push_back({ jump, loop->id, "repeat", true });
									break;
								}
						}
					}
					return {};
				}
				const std::string step = Add("step", FirstLine(Text(node)), node, column);
				Connect(pending, step);
				return { { step, "" } };
			}

			std::string_view code;
			int firstLine;
			int maxSteps;
			FunctionFlow flow;
			std::vector<std::string> returns;
			std::vector<Loop> loops;
		};

		TSNode FirstFunction(TSNode node)
		{
			if (Type(node) == "function_definition")
				return node;
			const uint32_t count = ts_node_named_child_count(node);
			for (uint32_t index = 0; index < count; ++index)
			{
				const TSNode found = FirstFunction(ts_node_named_child(node, index));
				if (!ts_node_is_null(found))
					return found;
			}
			return TSNode{};
		}
	}

	FunctionFlow BuildFunctionFlow(std::string_view code, int firstLine, int maxSteps)
	{
		const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(), ts_parser_delete);
		ts_parser_set_language(parser.get(), tree_sitter_cpp());
		const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
			ts_parser_parse_string(parser.get(), nullptr, code.data(), static_cast<uint32_t>(code.size())), ts_tree_delete);
		if (!tree)
			return {};
		const TSNode root = ts_tree_root_node(tree.get());
		const TSNode function = FirstFunction(root);
		Builder builder(code, firstLine, maxSteps);
		return builder.Build(ts_node_is_null(function) ? root : function);
	}

	void JoinRepeatedReturns(FunctionFlow& flow)
	{
		std::map<std::string, std::vector<std::size_t>> byText;
		int widest = 0;
		for (std::size_t index = 0; index < flow.steps.size(); ++index)
		{
			widest = (std::max)(widest, flow.steps[index].column);
			if (flow.steps[index].kind == "return")
				byText[flow.steps[index].text].push_back(index);
		}
		std::map<std::string, std::string> joinedInto;   // id -> the id kept
		std::set<std::size_t> dropped;
		for (const auto& [text, places] : byText)
		{
			if (places.size() < 2)
				continue;
			FlowStep& kept = flow.steps[places.front()];
			kept.text = text + "  (" + std::to_string(places.size()) + " places)";
			kept.column = widest + 1;
			// Level with the middle of its places, so the lines fan in instead of all running up to the first one.
			int rowSum = 0;
			for (const std::size_t place : places)
				rowSum += flow.steps[place].row;
			kept.row = (rowSum / static_cast<int>(places.size()));
			for (std::size_t place = 1; place < places.size(); ++place)
			{
				joinedInto[flow.steps[places[place]].id] = kept.id;
				dropped.insert(places[place]);
			}
		}
		if (dropped.empty())
			return;
		std::vector<FlowStep> steps;
		for (std::size_t index = 0; index < flow.steps.size(); ++index)
			if (dropped.count(index) == 0)
				steps.push_back(std::move(flow.steps[index]));
		flow.steps = std::move(steps);
		std::set<std::tuple<std::string, std::string, std::string>> seen;
		std::vector<FlowLink> links;
		for (FlowLink& link : flow.links)
		{
			if (const auto into = joinedInto.find(link.from); into != joinedInto.end())
				link.from = into->second;
			if (const auto into = joinedInto.find(link.to); into != joinedInto.end())
				link.to = into->second;
			if (seen.insert({ link.from, link.to, link.label }).second)
				links.push_back(std::move(link));
		}
		flow.links = std::move(links);
	}

	GraphFigure FigureOfFlow(const FunctionFlow& flow)
	{
		GraphFigure figure;
		for (const FlowStep& step : flow.steps)
		{
			const std::string kind = step.kind == "decision" || step.kind == "loop" ? "focus" : step.kind;
			figure.nodes.push_back({ step.id, step.text, kind, "line " + std::to_string(step.line), 1.0f,
				static_cast<float>(step.column) * 300.0f, static_cast<float>(step.row) * 64.0f, true });
		}
		for (const FlowLink& link : flow.links)
		{
			const std::optional<std::size_t> from = figure.IndexOf(link.from);
			const std::optional<std::size_t> to = figure.IndexOf(link.to);
			if (from && to)
				figure.edges.push_back({ *from, *to, 1.0f, link.back, link.label });
		}
		return figure;
	}
}

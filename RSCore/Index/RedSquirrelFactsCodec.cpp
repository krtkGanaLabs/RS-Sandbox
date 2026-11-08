#include "RedSquirrelFactsCodec.h"

#include <charconv>
#include <string_view>
#include <vector>

namespace redsquirrel
{
	namespace
	{
		void Field(std::string& out, std::string_view value)
		{
			out.push_back('\t');
			for (const char character : value)
			{
				switch (character)
				{
				case '\\': out += "\\\\"; break;
				case '\t': out += "\\t"; break;
				case '\n': out += "\\n"; break;
				case '\r': out += "\\r"; break;
				default: out.push_back(character);
				}
			}
		}

		void Field(std::string& out, int value)
		{
			Field(out, std::to_string(value));
		}

		std::vector<std::string> SplitFields(std::string_view line)
		{
			std::vector<std::string> fields(1);
			for (std::size_t index = 0; index < line.size(); ++index)
			{
				const char character = line[index];
				if (character == '\t')
					fields.emplace_back();
				else if (character == '\\' && index + 1 < line.size())
				{
					const char escaped = line[++index];
					fields.back().push_back(escaped == 't' ? '\t' : escaped == 'n' ? '\n' : escaped == 'r' ? '\r' : escaped);
				}
				else
					fields.back().push_back(character);
			}
			return fields;
		}

		int Number(const std::string& text)
		{
			int value = 0;
			std::from_chars(text.data(), text.data() + text.size(), value);
			return value;
		}

		bool SymbolKindFrom(const std::string& name, SymbolKind& kind)
		{
			for (int value = 0; value <= static_cast<int>(SymbolKind::Field); ++value)
			{
				if (name == SymbolKindName(static_cast<SymbolKind>(value)))
				{
					kind = static_cast<SymbolKind>(value);
					return true;
				}
			}
			return false;
		}
	}

	std::string EncodeFacts(const ParsedFile& file)
	{
		std::string out;
		const auto line = [&](char tag) { if (!out.empty()) out.push_back('\n'); out.push_back(tag); };
		for (const SymbolInfo& symbol : file.symbols)
		{
			line('S');
			Field(out, SymbolKindName(symbol.kind));
			Field(out, symbol.name);
			Field(out, symbol.qualifiedName);
			Field(out, symbol.span.startLine);
			Field(out, symbol.span.startColumn);
			Field(out, symbol.span.endLine);
			Field(out, symbol.span.endColumn);
			Field(out, symbol.signature);
			Field(out, symbol.parentQualifiedName);
			Field(out, symbol.isDefinition ? 1 : 0);
		}
		for (const IncludeInfo& include : file.includes)
		{
			line('I');
			Field(out, include.target);
			Field(out, include.isSystem ? 1 : 0);
			Field(out, include.line);
		}
		for (const CallSite& call : file.callSites)
		{
			line('C');
			Field(out, call.calleeName);
			Field(out, call.enclosingQualifiedName);
			Field(out, call.line);
			Field(out, call.receiverHint);
			Field(out, call.argumentCount);
			Field(out, call.argumentNames);
		}
		for (const Inheritance& inheritance : file.inherits)
		{
			line('H');
			Field(out, inheritance.derivedQualifiedName);
			Field(out, inheritance.baseName);
			Field(out, inheritance.access);
			Field(out, inheritance.line);
		}
		for (const VariableInfo& variable : file.variables)
		{
			line('V');
			Field(out, variable.name);
			Field(out, variable.typeName);
			Field(out, variable.scopeQualifiedName);
			Field(out, variable.isMember ? 1 : 0);
			Field(out, variable.line);
		}
		for (const TypeReference& reference : file.references)
		{
			line('R');
			Field(out, reference.name);
			Field(out, reference.enclosingQualifiedName);
			Field(out, reference.line);
		}
		for (const PassedFunction& passed : file.passedFunctions)
		{
			line('P');
			Field(out, passed.name);
			Field(out, passed.enclosingQualifiedName);
			Field(out, passed.line);
		}
		for (const MemberUse& use : file.memberUses)
		{
			line('U');
			Field(out, use.name);
			Field(out, use.enclosingQualifiedName);
			Field(out, use.line);
			Field(out, use.receiverHint);
			Field(out, use.isWrite ? 1 : 0);
		}
		return out;
	}

	bool DecodeFacts(const std::string& text, ParsedFile& file)
	{
		std::size_t start = 0;
		while (start < text.size())
		{
			std::size_t end = text.find('\n', start);
			if (end == std::string::npos)
				end = text.size();
			const std::vector<std::string> fields = SplitFields(std::string_view(text).substr(start, end - start));
			start = end + 1;
			const std::string& tag = fields[0];
			const std::size_t count = fields.size();
			if (tag == "S" && count == 11)
			{
				SymbolInfo symbol;
				if (!SymbolKindFrom(fields[1], symbol.kind))
					return false;
				symbol.name = fields[2];
				symbol.qualifiedName = fields[3];
				symbol.span = { Number(fields[4]), Number(fields[5]), Number(fields[6]), Number(fields[7]) };
				symbol.signature = fields[8];
				symbol.parentQualifiedName = fields[9];
				symbol.isDefinition = fields[10] == "1";
				file.symbols.push_back(std::move(symbol));
			}
			else if (tag == "I" && count == 4)
				file.includes.push_back({ fields[1], fields[2] == "1", Number(fields[3]) });
			else if (tag == "C" && count == 7)
				file.callSites.push_back({ fields[1], fields[2], Number(fields[3]), fields[4], Number(fields[5]), fields[6] });
			else if (tag == "H" && count == 5)
				file.inherits.push_back({ fields[1], fields[2], fields[3], Number(fields[4]) });
			else if (tag == "V" && count == 6)
				file.variables.push_back({ fields[1], fields[2], fields[3], fields[4] == "1", Number(fields[5]) });
			else if (tag == "R" && count == 4)
				file.references.push_back({ fields[1], fields[2], Number(fields[3]) });
			else if (tag == "P" && count == 4)
				file.passedFunctions.push_back({ fields[1], fields[2], Number(fields[3]) });
			else if (tag == "U" && count == 6)
				file.memberUses.push_back({ fields[1], fields[2], Number(fields[3]), fields[4], fields[5] == "1" });
			else
				return false;
		}
		return true;
	}
}

#include "RedSquirrelAnalysisRuleNames.h"

#include <cctype>
#include <map>
#include <vector>

namespace redsquirrel
{
	namespace
	{
		const std::map<std::string, std::string>& MsvcRuleTable()
		{
			static const std::map<std::string, std::string> table =
			{
				{ "C6001", "Using uninitialized memory" },
				{ "C6011", "Dereferencing NULL pointer" },
				{ "C6031", "Return value ignored" },
				{ "C6053", "Call may not zero-terminate string" },
				{ "C6054", "String may not be zero-terminated" },
				{ "C6200", "Index is out of valid index range for non-stack buffer" },
				{ "C6201", "Index is out of valid index range for stack buffer" },
				{ "C6262", "Excessive stack usage" },
				{ "C6263", "Using _alloca in a loop" },
				{ "C6271", "Extra argument passed to format function" },
				{ "C6272", "Non-float argument passed for floating-point format" },
				{ "C6273", "Non-integer passed as parameter when integer is required" },
				{ "C6297", "Arithmetic overflow: 32-bit value is shifted, then cast to 64-bit" },
				{ "C6326", "Potential comparison of a constant with another constant" },
				{ "C6385", "Reading invalid data" },
				{ "C6386", "Buffer overrun" },
				{ "C6387", "Argument may be NULL" },
				{ "C26110", "Caller failing to hold lock" },
				{ "C26111", "Caller failing to release lock" },
				{ "C26115", "Failing to release lock" },
				{ "C26117", "Releasing unheld lock" },
				{ "C26400", "Do not assign an owner<T> result to a raw pointer" },
				{ "C26401", "Do not delete a raw pointer that is not an owner<T>" },
				{ "C26403", "Reset or explicitly delete an owner<T> pointer" },
				{ "C26408", "Avoid malloc() and free()" },
				{ "C26409", "Avoid calling new and delete explicitly" },
				{ "C26432", "Define or delete all default operations of the type" },
				{ "C26433", "Function should be marked with override" },
				{ "C26434", "Function hides a non-virtual function" },
				{ "C26435", "Function should specify exactly one of virtual, override or final" },
				{ "C26436", "Type with a virtual function needs a virtual destructor" },
				{ "C26437", "Do not slice" },
				{ "C26439", "This kind of function may not throw, declare it noexcept" },
				{ "C26440", "Function can be declared noexcept" },
				{ "C26446", "Prefer gsl::at() to unchecked subscript operator" },
				{ "C26451", "Arithmetic overflow before widening" },
				{ "C26455", "Default constructor should not throw, declare it noexcept" },
				{ "C26462", "Pointer is assigned only once, mark it as pointer to const" },
				{ "C26472", "Do not use static_cast for arithmetic conversions" },
				{ "C26473", "Do not cast between pointer types of the same type" },
				{ "C26481", "Do not use pointer arithmetic" },
				{ "C26482", "Only index into arrays using constant expressions" },
				{ "C26485", "No array to pointer decay" },
				{ "C26490", "Do not use reinterpret_cast" },
				{ "C26491", "Do not use static_cast downcasts" },
				{ "C26493", "Do not use C-style casts" },
				{ "C26494", "Variable is uninitialized" },
				{ "C26495", "Uninitialized member variable" },
				{ "C26800", "Use of a moved-from object" },
				{ "C26816", "Pointer points to memory allocated on the stack" },
				{ "C26817", "Potentially expensive copy of variable in range-for loop" },
				{ "C26818", "Switch statement does not cover all cases" },
				{ "C26819", "Unannotated fall-through between switch labels" },
				{ "C26820", "Potentially expensive copy of value" },
				{ "C26822", "Dereferencing a null pointer" },
				{ "C26823", "Dereferencing a possibly null pointer" },
			};
			return table;
		}

		bool StartsWith(const std::string& text, const std::string& prefix)
		{
			return (text.compare(0, prefix.size(), prefix) == 0);
		}

		// "NullDereference" / "use-after-move" -> "Null dereference" / "Use after move".
		std::string Words(const std::string& id)
		{
			std::string words;
			for (const char letter : id)
			{
				const unsigned char byte = static_cast<unsigned char>(letter);
				if (letter == '-' || letter == '_')
				{
					words += ' ';
				}
				else if (std::isupper(byte) != 0 && !words.empty() && words.back() != ' ')
				{
					words += ' ';
					words += static_cast<char>(std::tolower(byte));
				}
				else
				{
					words += letter;
				}
			}
			if (!words.empty())
			{
				words[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(words[0])));
			}
			return words;
		}

		std::string ClangTidyName(const std::string& ruleId)
		{
			std::string rest = ruleId;
			if (StartsWith(rest, "clang-analyzer-"))
			{
				rest = rest.substr(std::string("clang-analyzer-").size());
				const size_t dot = rest.rfind('.');
				if (dot != std::string::npos)
				{
					rest = rest.substr(dot + 1);
				}
			}
			else
			{
				const size_t dash = rest.find('-');
				if (dash != std::string::npos && dash + 1 < rest.size())
				{
					rest = rest.substr(dash + 1);   // drop the category ("bugprone-")
				}
			}
			const std::string words = Words(rest);
			return (words.empty() ? ruleId : words);
		}
	}

	std::string AnalysisRuleName(const std::string& toolId, const std::string& ruleId)
	{
		if (toolId == "msvc")
		{
			const auto found = MsvcRuleTable().find(ruleId);
			return ((found != MsvcRuleTable().end()) ? found->second : ruleId);
		}
		if (toolId == "clang-tidy")
		{
			return ClangTidyName(ruleId);
		}
		return ruleId;
	}
}

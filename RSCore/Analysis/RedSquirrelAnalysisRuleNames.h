#pragma once
#include <string>

namespace redsquirrel
{
	// A readable name for an analyser rule: "msvc", "C6011" -> "Dereferencing NULL pointer".
	// clang-tidy ids become words; an unknown rule gives its id back.
	std::string AnalysisRuleName(const std::string& toolId, const std::string& ruleId);
}

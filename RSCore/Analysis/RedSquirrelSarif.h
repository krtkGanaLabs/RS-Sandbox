#pragma once
#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelStaticChecks.h"

namespace redsquirrel
{
	// One result of a SARIF 2.1.0 log, flattened: the analyser's own output (MSVC /analyze, clang, cppcheck, ours).
	struct SarifFinding
	{
		std::string tool;
		std::string toolVersion;
		std::string ruleId;
		std::string ruleName;    // the rule's shortDescription.text, else its name, else empty
		std::string level;       // error|warning|note
		std::string message;
		std::string path;        // relative to the root with '/', or absolute with '/' when outside it
		int line = 0;
		int column = 0;
		int endLine = 0;
		std::string helpUri;
		std::string fix;         // the first fix's replacement text, if any
		bool suppressed = false;
	};

	struct SarifReadResult
	{
		std::vector<SarifFinding> findings;
		std::vector<std::string> warnings;
		bool ok = false;
	};

	// Never throws: bad JSON gives ok=false and a warning.
	SarifReadResult ReadSarif(const std::string& text, const std::string& root);
	// Reads a .sarif file; a file that cannot be read gives ok=false and a warning that names it.
	SarifReadResult ReadSarifFile(const std::filesystem::path& file, const std::string& root);

	// check = checkPrefix + ruleId, severity = level; suppressed findings are skipped.
	std::vector<StaticFinding> ToStaticFindings(const std::vector<SarifFinding>& findings, const std::string& checkPrefix);
}

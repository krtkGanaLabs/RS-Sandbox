#include "RedSquirrelAnalysisSuppressions.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <tuple>

#include <nlohmann/json.hpp>

#include "RedSquirrelPaths.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	namespace
	{
		namespace fs = std::filesystem;

		std::string StringField(const nlohmann::json& object, const char* key)
		{
			const auto found = object.find(key);
			if (found == object.end() || !found->is_string())
			{
				return std::string();
			}
			return found->get<std::string>();
		}

		bool CharsEqual(char left, char right)
		{
#ifdef _WIN32
			return (std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right)));
#else
			return (left == right);
#endif
		}

		// Glob match: '*' any chars except '/', '**' any chars including '/'.
		bool GlobMatch(const std::string& pattern, size_t patternPos, const std::string& text, size_t textPos)
		{
			while (patternPos < pattern.size())
			{
				const char current = pattern[patternPos];
				if (current == '*')
				{
					const bool doubleStar = (patternPos + 1 < pattern.size() && pattern[patternPos + 1] == '*');
					const size_t afterStar = patternPos + (doubleStar ? 2 : 1);
					for (size_t end = textPos;; ++end)
					{
						if (GlobMatch(pattern, afterStar, text, end))
						{
							return true;
						}
						if (end >= text.size() || (!doubleStar && text[end] == '/'))
						{
							return false;
						}
					}
				}
				if (textPos >= text.size() || !CharsEqual(current, text[textPos]))
				{
					return false;
				}
				++patternPos;
				++textPos;
			}
			return (textPos == text.size());
		}

		bool CheckMatches(const std::string& pattern, const std::string& check)
		{
			if (pattern.size() >= 2 && pattern.compare(pattern.size() - 2, 2, ":*") == 0)
			{
				return (check.compare(0, pattern.size() - 1, pattern, 0, pattern.size() - 1) == 0);
			}
			return (pattern == check);
		}

		bool SameKey(const AnalysisSuppression& left, const AnalysisSuppression& right)
		{
			return (left.check == right.check && left.path == right.path && left.line == right.line);
		}
	}

	std::string AnalysisSuppressionsPath(const std::string& root)
	{
		return ToUtf8(FromUtf8(root) / ".redsquirrel" / "analysis-suppressions.json");
	}

	AnalysisSuppressions ParseAnalysisSuppressions(const std::string& jsonText)
	{
		AnalysisSuppressions result;
		const nlohmann::json document = nlohmann::json::parse(jsonText, nullptr, false);
		if (document.is_discarded() || !document.is_object())
		{
			result.warnings.push_back("analysis suppressions: not valid JSON, ignored");
			return result;
		}
		const auto list = document.find("suppressions");
		if (list == document.end() || !list->is_array())
		{
			result.warnings.push_back("analysis suppressions: no \"suppressions\" array");
			return result;
		}
		size_t index = 0;
		for (const nlohmann::json& item : *list)
		{
			const size_t entryIndex = index++;
			if (!item.is_object())
			{
				result.warnings.push_back("analysis suppressions: entry " + std::to_string(entryIndex) + " is not an object, skipped");
				continue;
			}
			AnalysisSuppression entry;
			entry.check = StringField(item, "check");
			entry.path = StringField(item, "path");
			entry.reason = StringField(item, "reason");
			entry.by = StringField(item, "by");
			entry.added = StringField(item, "added");
			const auto lineField = item.find("line");
			if (lineField != item.end() && lineField->is_number_integer())
			{
				entry.line = lineField->get<int>();
			}
			if (entry.check.empty())
			{
				result.warnings.push_back("analysis suppressions: entry " + std::to_string(entryIndex) + " has no check, skipped");
				continue;
			}
			if (entry.reason.empty())
			{
				result.warnings.push_back("analysis suppressions: entry " + std::to_string(entryIndex) + " has no reason, skipped");
				continue;
			}
			result.entries.push_back(std::move(entry));
		}
		return result;
	}

	AnalysisSuppressions ReadAnalysisSuppressions(const std::string& root)
	{
		const std::string path = AnalysisSuppressionsPath(root);
		std::error_code errorCode;
		if (!fs::exists(path, errorCode))
		{
			return AnalysisSuppressions();
		}
		std::ifstream input(path, std::ios::binary);
		if (!input)
		{
			AnalysisSuppressions unreadable;
			unreadable.warnings.push_back("analysis suppressions: cannot read " + path);
			return unreadable;
		}
		std::stringstream buffer;
		buffer << input.rdbuf();
		return ParseAnalysisSuppressions(buffer.str());
	}

	std::string AnalysisSuppressionsJson(const AnalysisSuppressions& suppressions)
	{
		std::vector<AnalysisSuppression> sorted = suppressions.entries;
		std::stable_sort(sorted.begin(), sorted.end(), [](const AnalysisSuppression& left, const AnalysisSuppression& right)
			{
				return (std::tie(left.check, left.path, left.line) < std::tie(right.check, right.path, right.line));
			});
		nlohmann::json list = nlohmann::json::array();
		for (const AnalysisSuppression& entry : sorted)
		{
			nlohmann::json item = nlohmann::json::object();
			item["check"] = entry.check;
			if (!entry.path.empty())
			{
				item["path"] = entry.path;
			}
			if (entry.line != 0)
			{
				item["line"] = entry.line;
			}
			item["reason"] = entry.reason;
			if (!entry.by.empty())
			{
				item["by"] = entry.by;
			}
			if (!entry.added.empty())
			{
				item["added"] = entry.added;
			}
			list.push_back(std::move(item));
		}
		nlohmann::json document = nlohmann::json::object();
		document["version"] = 1;
		document["suppressions"] = std::move(list);
		return (document.dump(2) + "\n");
	}

	bool AddAnalysisSuppression(const std::string& root, const AnalysisSuppression& suppression, std::string& error)
	{
		AnalysisSuppressions current = ReadAnalysisSuppressions(root);
		bool replaced = false;
		for (AnalysisSuppression& existing : current.entries)
		{
			if (SameKey(existing, suppression))
			{
				existing = suppression;
				replaced = true;
				break;
			}
		}
		if (!replaced)
		{
			current.entries.push_back(suppression);
		}
		const std::string text = AnalysisSuppressionsJson(current);
		const fs::path target = fs::path(AnalysisSuppressionsPath(root));
		std::error_code errorCode;
		fs::create_directories(target.parent_path(), errorCode);
		if (errorCode)
		{
			error = "cannot create " + target.parent_path().generic_string() + ": " + errorCode.message();
			return false;
		}
		const fs::path temporary = fs::path(target.generic_string() + ".tmp");
		{
			std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
			if (!output)
			{
				error = "cannot write " + temporary.generic_string();
				return false;
			}
			output << text;
			output.flush();
			if (!output)
			{
				error = "writing failed: " + temporary.generic_string();
				fs::remove(temporary, errorCode);
				return false;
			}
		}
		fs::rename(temporary, target, errorCode);
		if (errorCode)
		{
			error = "cannot replace " + target.generic_string() + ": " + errorCode.message();
			fs::remove(temporary, errorCode);
			return false;
		}
		return true;
	}

	void AddAnalysisSuppressionAsync(const std::string& root, const AnalysisSuppression& suppression, std::function<void(bool, const std::string&)> done)
	{
		TaskHub::Instance().Submit("Save suppression", TaskKind::Checks, [&root, &suppression, done](TaskContext&)
		{
			try
			{
				std::string error;
				const bool saved = AddAnalysisSuppression(root, suppression, error);
				done(saved, error);
			}
			catch (...)
			{
			}
		});
	}

	bool SuppressionMatches(const AnalysisSuppression& suppression, const StaticFinding& finding)
	{
		if (!CheckMatches(suppression.check, finding.check))
		{
			return false;
		}
		if (suppression.line != 0 && suppression.line != finding.line)
		{
			return false;
		}
		if (suppression.path.empty())
		{
			return true;
		}
		std::string findingPath = finding.path;
		std::replace(findingPath.begin(), findingPath.end(), '\\', '/');
		return GlobMatch(suppression.path, 0, findingPath, 0);
	}

	std::vector<StaticFinding> ApplyAnalysisSuppressions(const AnalysisSuppressions& suppressions, const std::vector<StaticFinding>& findings,
		std::vector<StaticFinding>* suppressedOut)
	{
		std::vector<StaticFinding> kept;
		for (const StaticFinding& finding : findings)
		{
			const bool hidden = std::any_of(suppressions.entries.begin(), suppressions.entries.end(),
				[&finding](const AnalysisSuppression& entry) { return SuppressionMatches(entry, finding); });
			if (hidden)
			{
				if (suppressedOut != nullptr)
				{
					suppressedOut->push_back(finding);
				}
			}
			else
			{
				kept.push_back(finding);
			}
		}
		return kept;
	}
}

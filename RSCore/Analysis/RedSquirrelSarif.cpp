#include "RedSquirrelSarif.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <string_view>

#include <nlohmann/json.hpp>

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		std::string StringOf(const Json& object, const char* key)
		{
			if (!object.is_object())
			{
				return std::string();
			}
			const auto found = object.find(key);
			if (found == object.end() || !found->is_string())
			{
				return std::string();
			}
			return found->get<std::string>();
		}

		int IntOf(const Json& object, const char* key)
		{
			if (!object.is_object())
			{
				return 0;
			}
			const auto found = object.find(key);
			if (found == object.end() || !found->is_number_integer())
			{
				return 0;
			}
			return found->get<int>();
		}

		const Json* ObjectAt(const Json& object, const char* key)
		{
			if (!object.is_object())
			{
				return nullptr;
			}
			const auto found = object.find(key);
			if (found == object.end() || !found->is_object())
			{
				return nullptr;
			}
			return &*found;
		}

		const Json* FirstOf(const Json& object, const char* key)
		{
			if (!object.is_object())
			{
				return nullptr;
			}
			const auto found = object.find(key);
			if (found == object.end() || !found->is_array() || found->empty())
			{
				return nullptr;
			}
			return &(*found)[0];
		}

		int HexValue(char digit)
		{
			if (digit >= '0' && digit <= '9')
			{
				return (digit - '0');
			}
			if (digit >= 'a' && digit <= 'f')
			{
				return (digit - 'a' + 10);
			}
			if (digit >= 'A' && digit <= 'F')
			{
				return (digit - 'A' + 10);
			}
			return -1;
		}

		std::string PercentDecode(const std::string& text)
		{
			std::string decoded;
			for (size_t index = 0; index < text.size(); ++index)
			{
				if (text[index] == '%' && index + 2 < text.size() && HexValue(text[index + 1]) >= 0 && HexValue(text[index + 2]) >= 0)
				{
					decoded += static_cast<char>(HexValue(text[index + 1]) * 16 + HexValue(text[index + 2]));
					index += 2;
				}
				else
				{
					decoded += text[index];
				}
			}
			return decoded;
		}

		std::string Lower(std::string text)
		{
			for (char& letter : text)
			{
				letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			}
			return text;
		}

		bool IsDriveStart(const std::string& text)
		{
			return (text.size() >= 2 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':');
		}

		// "file:///D:/x" -> "D:/x", "file:///home/x" -> "/home/x", "a\b" -> "a/b", %20 decoded.
		std::string UriToPath(std::string uri)
		{
			if (Lower(uri.substr(0, 5)) == "file:")
			{
				uri.erase(0, 5);
				if (uri.compare(0, 2, "//") == 0)
				{
					const size_t slash = uri.find('/', 2);
					uri = (slash == std::string::npos) ? std::string() : uri.substr(slash);   // drop the host
				}
			}
			uri = PercentDecode(uri);
			std::replace(uri.begin(), uri.end(), '\\', '/');
			if (uri.size() >= 3 && uri[0] == '/' && IsDriveStart(uri.substr(1)))
			{
				uri.erase(0, 1);
			}
			return uri;
		}

		bool IsAbsolute(const std::string& path)
		{
			return (!path.empty() && (path[0] == '/' || IsDriveStart(path)));
		}

		std::string Normalise(std::string path)
		{
			std::replace(path.begin(), path.end(), '\\', '/');
			return path;
		}

		std::string RelativeToRoot(const std::string& path, const std::string& rootRaw)
		{
			std::string root = Normalise(rootRaw);
			while (!root.empty() && root.back() == '/')
			{
				root.pop_back();
			}
			if (root.empty() || path.size() <= root.size() + 1 || path[root.size()] != '/')
			{
				return path;
			}
			if (Lower(path.substr(0, root.size())) != Lower(root))
			{
				return path;
			}
			return path.substr(root.size() + 1);
		}

		std::string JoinBase(const std::string& base, const std::string& relative)
		{
			if (base.empty())
			{
				return relative;
			}
			if (base.back() == '/')
			{
				return (base + relative);
			}
			return (base + "/" + relative);
		}

		std::string LevelOf(const Json& result, const Json* rule)
		{
			std::string level = StringOf(result, "level");
			if (level.empty() && rule != nullptr)
			{
				const Json* configuration = ObjectAt(*rule, "defaultConfiguration");
				if (configuration != nullptr)
				{
					level = StringOf(*configuration, "level");
				}
			}
			if (level == "error" || level == "warning" || level == "note")
			{
				return level;
			}
			if (level == "none")
			{
				return "note";
			}
			return "warning";
		}

		std::string MessageOf(const Json& result, const Json* rule)
		{
			const Json* message = ObjectAt(result, "message");
			if (message == nullptr)
			{
				return std::string();
			}
			std::string text = StringOf(*message, "text");
			if (!text.empty())
			{
				return text;
			}
			const std::string messageId = StringOf(*message, "id");
			if (messageId.empty() || rule == nullptr)
			{
				return messageId;
			}
			const Json* strings = ObjectAt(*rule, "messageStrings");
			const Json* entry = (strings != nullptr) ? ObjectAt(*strings, messageId.c_str()) : nullptr;
			text = (entry != nullptr) ? StringOf(*entry, "text") : std::string();
			if (text.empty())
			{
				return messageId;
			}
			// Substitute {0}, {1}... from message.arguments.
			const auto arguments = message->find("arguments");
			if (arguments != message->end() && arguments->is_array())
			{
				for (size_t index = 0; index < arguments->size(); ++index)
				{
					if (!(*arguments)[index].is_string())
					{
						continue;
					}
					const std::string token = "{" + std::to_string(index) + "}";
					for (size_t at = text.find(token); at != std::string::npos; at = text.find(token, at))
					{
						const std::string value = (*arguments)[index].get<std::string>();
						text.replace(at, token.size(), value);
						at += value.size();
					}
				}
			}
			return text;
		}

		const Json* FindRule(const Json& rules, const Json& result, std::string& ruleId)
		{
			ruleId = StringOf(result, "ruleId");
			if (rules.is_array())
			{
				const auto indexIt = result.find("ruleIndex");
				if (indexIt != result.end() && indexIt->is_number_integer())
				{
					const long long index = indexIt->get<long long>();
					if (index >= 0 && static_cast<size_t>(index) < rules.size() && rules[static_cast<size_t>(index)].is_object())
					{
						if (ruleId.empty())
						{
							ruleId = StringOf(rules[static_cast<size_t>(index)], "id");
						}
						return &rules[static_cast<size_t>(index)];
					}
				}
				for (const Json& rule : rules)
				{
					if (!ruleId.empty() && StringOf(rule, "id") == ruleId)
					{
						return &rule;
					}
				}
			}
			return nullptr;
		}

		// MSVC names its driver "Microsoft (R) C/C++ Optimizing Compiler"; everywhere else RedSquirrel calls it msvc.
		std::string_view ShortToolName(const std::string& tool)
		{
			const std::string lower = Lower(tool);
			if (lower.find("microsoft") != std::string::npos)
				return "msvc";
			return lower;
		}

		void ReadResult(const Json& result, const Json& rules, const Json& artifacts, const std::string& tool, const std::string& toolVersion,
			const std::map<std::string, std::string>& bases, const std::string& root, size_t runIndex, SarifReadResult& out)
		{
			if (!result.is_object())
			{
				out.warnings.push_back("run " + std::to_string(runIndex) + ": a result is not an object");
				return;
			}
			const Json* location = FirstOf(result, "locations");
			const Json* physical = (location != nullptr) ? ObjectAt(*location, "physicalLocation") : nullptr;
			const Json* artifact = (physical != nullptr) ? ObjectAt(*physical, "artifactLocation") : nullptr;
			// MSVC names the file only by its index into the run's artifacts list: { "index": 0 }.
			if (artifact != nullptr && StringOf(*artifact, "uri").empty())
			{
				const auto index = artifact->find("index");
				if (index != artifact->end() && index->is_number_integer() && artifacts.is_array())
				{
					const long long at = index->get<long long>();
					if (at >= 0 && at < static_cast<long long>(artifacts.size()))
					{
						const Json* listed = ObjectAt(artifacts[static_cast<size_t>(at)], "location");
						if (listed != nullptr)
							artifact = listed;
					}
				}
			}
			const std::string uri = (artifact != nullptr) ? StringOf(*artifact, "uri") : std::string();
			if (uri.empty())
			{
				out.warnings.push_back("run " + std::to_string(runIndex) + ": result " + StringOf(result, "ruleId") + " has no location, skipped");
				return;
			}

			SarifFinding finding;
			finding.tool = tool;
			finding.toolVersion = toolVersion;
			const Json* rule = FindRule(rules, result, finding.ruleId);
			finding.level = LevelOf(result, rule);
			finding.message = MessageOf(result, rule);
			if (rule != nullptr)
			{
				finding.helpUri = StringOf(*rule, "helpUri");
				const Json* shortDescription = ObjectAt(*rule, "shortDescription");
				finding.ruleName = (shortDescription != nullptr) ? StringOf(*shortDescription, "text") : std::string();
				if (finding.ruleName.empty())
				{
					finding.ruleName = StringOf(*rule, "name");
				}
			}

			std::string path = UriToPath(uri);
			const std::string baseId = StringOf(*artifact, "uriBaseId");
			if (!IsAbsolute(path) && !baseId.empty())
			{
				const auto base = bases.find(baseId);
				if (base != bases.end())
				{
					path = JoinBase(base->second, path);
				}
			}
			finding.path = RelativeToRoot(path, root);

			const Json* region = ObjectAt(*physical, "region");
			if (region != nullptr)
			{
				finding.line = IntOf(*region, "startLine");
				finding.column = IntOf(*region, "startColumn");
				finding.endLine = IntOf(*region, "endLine");
			}

			const auto suppressions = result.find("suppressions");
			finding.suppressed = (suppressions != result.end() && suppressions->is_array() && !suppressions->empty());

			const Json* fix = FirstOf(result, "fixes");
			const Json* change = (fix != nullptr) ? FirstOf(*fix, "artifactChanges") : nullptr;
			const Json* replacement = (change != nullptr) ? FirstOf(*change, "replacements") : nullptr;
			const Json* inserted = (replacement != nullptr) ? ObjectAt(*replacement, "insertedContent") : nullptr;
			if (inserted != nullptr)
			{
				finding.fix = StringOf(*inserted, "text");
			}
			out.findings.push_back(std::move(finding));
		}
	}

	SarifReadResult ReadSarif(const std::string& text, const std::string& root)
	{
		SarifReadResult out;
		try
		{
			const Json log = Json::parse(text, nullptr, false);
			if (log.is_discarded() || !log.is_object())
			{
				out.warnings.push_back("not valid SARIF JSON");
				return out;
			}
			const auto runs = log.find("runs");
			if (runs == log.end() || !runs->is_array())
			{
				out.warnings.push_back("no runs array");
				return out;
			}
			size_t runIndex = 0;
			for (const Json& run : *runs)
			{
				++runIndex;
				if (!run.is_object())
				{
					out.warnings.push_back("run " + std::to_string(runIndex) + " is not an object");
					continue;
				}
				const Json* tool = ObjectAt(run, "tool");
				const Json* driver = (tool != nullptr) ? ObjectAt(*tool, "driver") : nullptr;
				std::string toolName;
				std::string toolVersion;
				static const Json noRules = Json::array();
				const Json* rules = &noRules;
				if (driver != nullptr)
				{
					toolName = std::string(ShortToolName(StringOf(*driver, "name")));
					toolVersion = StringOf(*driver, "version");
					if (toolVersion.empty())
					{
						toolVersion = StringOf(*driver, "semanticVersion");
					}
					const auto rulesIt = driver->find("rules");
					if (rulesIt != driver->end() && rulesIt->is_array())
					{
						rules = &*rulesIt;
					}
				}
				std::map<std::string, std::string> bases;
				const Json* originals = ObjectAt(run, "originalUriBaseIds");
				if (originals != nullptr)
				{
					for (auto entry = originals->begin(); entry != originals->end(); ++entry)
					{
						std::string baseUri = UriToPath(StringOf(entry.value(), "uri"));
						bases[entry.key()] = baseUri;
					}
				}
				const auto results = run.find("results");
				if (results == run.end() || !results->is_array())
				{
					continue;
				}
				static const Json noArtifacts = Json::array();
				const auto artifactList = run.find("artifacts");
				const Json& artifacts = (artifactList != run.end() && artifactList->is_array()) ? *artifactList : noArtifacts;
				for (const Json& result : *results)
				{
					ReadResult(result, *rules, artifacts, toolName, toolVersion, bases, root, runIndex, out);
				}
			}
			out.ok = true;
		}
		catch (const std::exception& error)
		{
			out.ok = false;
			out.warnings.push_back(std::string("SARIF read failed: ") + error.what());
		}
		return out;
	}

	std::vector<StaticFinding> ToStaticFindings(const std::vector<SarifFinding>& findings, const std::string& checkPrefix)
	{
		std::vector<StaticFinding> converted;
		for (const SarifFinding& finding : findings)
		{
			if (finding.suppressed)
			{
				continue;
			}
			const int endLine = (finding.endLine > 0) ? finding.endLine : finding.line;
			converted.emplace_back(checkPrefix + finding.ruleId, finding.path, finding.line, endLine, std::string(), finding.message, finding.level);
		}
		return converted;
	}
}

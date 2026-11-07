#include "RedSquirrelProviderConfig.h"

#include <set>

namespace redsquirrel
{
	const char* ProviderKindName(ProviderKind kind)
	{
		return kind == ProviderKind::Anthropic ? "anthropic" : kind == ProviderKind::M365Copilot ? "m365-copilot" : "chat-completions";
	}

	Json ProvidersToJson(const std::vector<ProviderSettings>& providers)
	{
		Json rows = Json::array();
		for (const ProviderSettings& provider : providers)
			rows.push_back({ { "name", provider.name }, { "kind", ProviderKindName(provider.kind) }, { "base_url", provider.baseUrl },
				{ "model", provider.model }, { "api_key_env", provider.apiKeyEnv }, { "stream", provider.stream },
				{ "cache_prompt", provider.cachePrompt }, { "timeout_seconds", provider.timeoutSeconds }, { "max_retries", provider.maxRetries },
				{ "tools", provider.tools } });
		return rows;
	}

	std::string ProvidersFromJson(const Json& rows, std::vector<ProviderSettings>& providers)
	{
		if (!rows.is_array() || rows.empty())
			return "The model list is empty";
		std::vector<ProviderSettings> read;
		std::set<std::string> names;
		for (const Json& row : rows)
		{
			if (!row.is_object())
				return "A model entry is not an object";
			ProviderSettings provider;
			provider.name = row.value("name", std::string());
			const std::string kind = row.value("kind", std::string());
			provider.baseUrl = row.value("base_url", std::string());
			provider.model = row.value("model", std::string());
			provider.apiKeyEnv = row.value("api_key_env", std::string());
			provider.stream = row.value("stream", true);
			provider.cachePrompt = row.value("cache_prompt", true);
			provider.timeoutSeconds = row.value("timeout_seconds", 120);
			provider.maxRetries = row.value("max_retries", 3);
			provider.tools = row.value("tools", true);
			if (provider.name.empty())
				return "Every model needs a name";
			if (!names.insert(provider.name).second)
				return ("The name " + provider.name + " is used twice");
			if (kind == "anthropic")
				provider.kind = ProviderKind::Anthropic;
			else if (kind == "chat-completions")
				provider.kind = ProviderKind::ChatCompletions;
			else if (kind == "m365-copilot")
				provider.kind = ProviderKind::M365Copilot;
			else
				return (provider.name + ": the kind must be anthropic, chat-completions or m365-copilot");
			if (provider.baseUrl.rfind("https://", 0) != 0 && provider.baseUrl.rfind("http://", 0) != 0)
				return (provider.name + ": the address must start with https:// or http://");
			if (provider.model.empty() && provider.kind != ProviderKind::M365Copilot)   // M365 Copilot picks its own model
				return (provider.name + ": no model named");
			if (provider.timeoutSeconds < 5 || provider.maxRetries < 0)
				return (provider.name + ": timeout must be at least 5 s and retries not negative");
			read.push_back(std::move(provider));
		}
		providers = std::move(read);
		return "";
	}
}

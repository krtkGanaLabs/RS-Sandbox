#include "RedSquirrelQuickModel.h"

#include <cctype>

#include "RedSquirrelGitWorkspace.h"

namespace redsquirrel
{
	namespace
	{
		ProviderSettings ForQuickTasks(ProviderSettings settings, std::chrono::milliseconds budget)
		{
			settings.timeoutSeconds = static_cast<int>(std::max<long long>(1, (budget.count() + 999) / 1000));
			settings.maxRetries = 0;   // a retry would blow the budget
			settings.stream = false;
			settings.tools = false;
			return settings;
		}

		std::string Lower(std::string text)
		{
			for (char& character : text)
				character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
			return text;
		}

		std::string Trimmed(std::string text)
		{
			const auto isSpace = [](unsigned char character) { return std::isspace(character) != 0; };
			while (!text.empty() && (isSpace(static_cast<unsigned char>(text.back())) || text.back() == '"' || text.back() == '\'' || text.back() == '`' || text.back() == '.'))
				text.pop_back();
			std::size_t start = 0;
			while (start < text.size() && (isSpace(static_cast<unsigned char>(text[start])) || text[start] == '"' || text[start] == '\'' || text[start] == '`'))
				++start;
			return text.substr(start);
		}
	}

	std::string TitleFallback(const std::string& question)
	{
		std::string line = Trimmed(question.substr(0, question.find('\n')));
		if (line.size() <= 60)
			return line;
		const std::size_t space = line.rfind(' ', 57);
		return (line.substr(0, space == std::string::npos || space < 20 ? 57 : space) + "...");
	}

	std::string FlowByKeywords(const std::string& message)
	{
		// A request to change code starts with what to do; a question usually does not.
		static const char* const verbs[] = { "add", "change", "fix", "rename", "refactor", "implement", "remove", "replace", "make",
			"update", "write", "create", "move", "extract", "delete", "clamp", "split", "merge", "convert", "port" };
		std::string first = Lower(Trimmed(message));
		first = first.substr(0, first.find_first_of(" \t\n,:"));
		for (const char* verb : verbs)
			if (first == verb)
				return "Build";
		return "Ask";
	}

	QuickModel::QuickModel(ProviderSettings settings, std::shared_ptr<HttpTransport> transport, std::chrono::milliseconds budget)
		: provider(ForQuickTasks(settings, budget), std::move(transport)), name(settings.name)
	{
	}

	std::optional<std::string> QuickModel::Ask(const std::string& instructions, const std::string& text, int maxTokens) const
	{
		ChatRequest request;
		request.system = instructions;
		request.messages.push_back({ ChatRole::User, text, {}, {}, false });
		request.maxTokens = maxTokens;
		request.temperature = 0.1;
		const ModelTurn turn = provider.Complete(request);
		if (!turn.error.empty())
			return std::nullopt;
		std::string answer = Trimmed(turn.text.substr(0, turn.text.find('\n')));
		if (answer.empty())
			return std::nullopt;
		return answer;
	}

	std::string QuickModel::Title(const std::string& question) const
	{
		const std::optional<std::string> title = Ask("Give a short title (at most six words) for this question about code. "
			"Answer with the title only, no quotes.", question.substr(0, 2000), 24);
		if (!title || title->size() > 60 || title->size() < 3)
			return TitleFallback(question);
		return *title;
	}

	std::string QuickModel::CommitMessage(const std::string& summary, const std::vector<std::string>& files) const
	{
		const std::string fallback = redsquirrel::CommitMessage(summary, files);
		if (fallback == Trimmed(summary.substr(0, summary.find('\n'))) || summary.empty())
			return fallback;   // already in the team format, or nothing to word
		std::string listed;
		for (std::size_t index = 0; index < files.size() && index < 8; ++index)
			listed += (index == 0 ? "" : ", ") + files[index];
		const std::optional<std::string> worded = Ask("Write one git commit message for this change in the form type(scope): summary, "
			"where type is feat, fix, refactor, test, docs or chore, scope is one short word, and the summary is imperative and under 70 "
			"characters. Answer with the message only.", "Change: " + summary + "\nFiles: " + listed, 40);
		if (!worded)
			return fallback;
		const std::string checked = redsquirrel::CommitMessage(*worded, files);
		return checked == *worded ? checked : fallback;   // only an answer in the team format is used
	}

	std::string QuickModel::ChooseFlow(const std::string& message) const
	{
		const std::optional<std::string> answer = Ask("Does this message ask to change code (Build) or only ask a question about it "
			"(Ask)? Answer with exactly one word: Build or Ask.", message.substr(0, 1500), 4);
		if (answer)
		{
			const std::string word = Lower(*answer);
			if (word.rfind("build", 0) == 0)
				return "Build";
			if (word.rfind("ask", 0) == 0)
				return "Ask";
		}
		return FlowByKeywords(message);
	}

	void QuickModelHolder::Set(std::shared_ptr<const QuickModel> next)
	{
		std::scoped_lock lock(mutex);
		model = std::move(next);
	}

	std::shared_ptr<const QuickModel> QuickModelHolder::Get() const
	{
		std::scoped_lock lock(mutex);
		return model;
	}
}

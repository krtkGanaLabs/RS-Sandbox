#include "RedSquirrelReviewEvalCommands.h"

#include <ctime>

#include "RedSquirrelPaths.h"
#include "RedSquirrelReviewEval.h"

namespace redsquirrel
{
	void AddReviewEvalCommands(CommandRegistry& registry, std::filesystem::path root, std::filesystem::path dataFolder)
	{
		registry.Add({ "review", "review_eval",
			"Run the PR review evaluation set against this repository: each known branch is reviewed by the Review job on the rules (no model, no network) and scored "
			"as found / missed / invented, with the time and the tokens, then compared with the last saved run. The cases are tests/eval/reviews.json.",
			{ { "cases", ParameterKind::Text, "A review case file; empty is the one that ships with the program", false, "", {}, {}, {} },
			  { "verbose", ParameterKind::Toggle, "Show the time of every step of every case, with the git processes in it", false, false, {}, {}, {} } },
			CommandTier::Navigate, [root, dataFolder](const Json& arguments)
			{
				const std::string given = arguments.is_object() ? arguments.value("cases", std::string()) : std::string();
				std::string error;
				const std::vector<ReviewCase> cases = ReadReviewCases(given.empty() ? ReviewCasesFile() : FromUtf8(given), error);
				if (!error.empty())
					return CommandResult::Failed(error);
				ReviewEvalStore store(dataFolder / "revieweval");
				const std::optional<ReviewRun> last = store.Latest();
				ReviewEvalSetup setup;
				setup.repoRoot = root;
				setup.dataFolder = dataFolder / "revieweval" / "jobs";
				ReviewRun run;
				char when[40] = {};
				const std::time_t now = std::time(nullptr);
				std::tm parts{};
#ifdef _WIN32
				localtime_s(&parts, &now);
#else
				localtime_r(&now, &parts);
#endif
				std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &parts);
				run.when = when;
				run.slot = "rules";
				for (const ReviewCase& reviewCase : cases)
					run.rows.push_back(ScoreReview(reviewCase, RunReviewCase(reviewCase, setup, nullptr)));
				store.Save(run);
				CommandResult result;
				result.text = ReviewRunText(run, CompareReviewRuns(run, last ? &*last : nullptr), arguments.is_object() && arguments.value("verbose", false));
				result.data = ReviewRunToJson(run);
				result.data["score"] = run.Score();
				return result;
			} });
	}
}

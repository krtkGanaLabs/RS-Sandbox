#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace redsquirrel
{
	// The words and the timing of a page that waits for work (git, Azure DevOps, the index): what it waits for, since
	// when, how far it is, and after kWaitingSlowSeconds the reason and a Retry. No ImGui and no clock in here: the caller
	// passes the seconds, so the tests can walk through the time.
	constexpr double kWaitingCaptionSeconds = 2.0;    // a short wait stays a quiet placeholder; the sentence comes after this
	constexpr double kWaitingSlowSeconds = 20.0;      // from here the page says why and offers Retry

	enum class WaitingPhase { Quick, Caption, Slow };

	struct WaitingFacts
	{
		std::string what;        // the sentence the page used to show, without dots: "Reading your branches"
		double elapsed = 0.0;    // seconds since the wait began
		int done = 0;            // progress, when the work reports it
		int total = 0;           // 0 or less: not known
		bool queued = false;     // the job has not started
		int ahead = -1;          // queued jobs in front of it; below 0: not known
		std::string blocker;     // what the work waits for: "the index"
		std::string reason;      // a cause the page knows, e.g. "Azure DevOps not answering"; wins over the rest
		bool stalled = false;    // running, but silent for longer than its stall time
	};

	struct WaitingText
	{
		WaitingPhase phase = WaitingPhase::Quick;
		std::string caption;     // Caption and Slow: "Reading your branches... 5 s"
		std::string title;       // Slow: "Still waiting: reading your branches"
		std::string reason;      // Slow: why
		bool offerRetry = false;
	};

	inline WaitingPhase WaitingPhaseFor(double elapsed)
	{
		if (elapsed >= kWaitingSlowSeconds)
			return WaitingPhase::Slow;
		if (elapsed >= kWaitingCaptionSeconds)
			return WaitingPhase::Caption;
		return WaitingPhase::Quick;
	}

	// "5 s", "1 min 5 s".
	inline std::string FormatWaitingElapsed(double elapsed)
	{
		const int seconds = (std::max)(0, static_cast<int>(elapsed));
		if (seconds >= 60)
			return (std::to_string(seconds / 60) + " min " + std::to_string(seconds % 60) + " s");
		return (std::to_string(seconds) + " s");
	}

	// " 63 %" when the progress is known, else "".
	inline std::string WaitingPercent(int done, int total)
	{
		if (total <= 0)
			return std::string();
		const int clamped = (std::max)(0, (std::min)(done, total));
		return (" " + std::to_string(static_cast<int>((static_cast<long long>(clamped) * 100) / total)) + " %");
	}

	inline std::string WaitingReason(const WaitingFacts& facts)
	{
		if (!facts.reason.empty())
			return facts.reason;
		if (facts.queued)
			return (facts.ahead > 0 ? "Waiting for a free worker (" + std::to_string(facts.ahead) + " ahead)" : std::string("Waiting for a free worker"));
		if (!facts.blocker.empty())
			return ("Waiting for " + facts.blocker + WaitingPercent(facts.done, facts.total));
		if (facts.stalled)
			return "It has not reported anything for a while";
		if (facts.total > 0)
			return ("Working" + WaitingPercent(facts.done, facts.total));
		return "It is taking longer than usual";
	}

	inline WaitingText DescribeWaiting(const WaitingFacts& facts)
	{
		WaitingText text;
		text.phase = WaitingPhaseFor(facts.elapsed);
		if (text.phase == WaitingPhase::Quick)
			return text;
		text.caption = facts.what + "..." + ((text.phase == WaitingPhase::Caption && facts.total > 0) ? WaitingPercent(facts.done, facts.total) : std::string())
			+ "  \xC2\xB7  " + FormatWaitingElapsed(facts.elapsed);
		if (text.phase == WaitingPhase::Slow)
		{
			std::string lowered = facts.what;
			if (!lowered.empty() && lowered[0] >= 'A' && lowered[0] <= 'Z')
				lowered[0] = static_cast<char>(lowered[0] - 'A' + 'a');
			text.title = "Still waiting: " + lowered;
			text.reason = WaitingReason(facts);
			text.offerRetry = true;
		}
		return text;
	}

	// One entry of the task hub's active list, reduced to what the queue position needs.
	struct WaitingQueueEntry
	{
		std::uint64_t id = 0;
		int laneRank = 1;        // 0 Interactive, 1 Normal, 2 Background
		double queuedAt = 0.0;
		bool queued = false;     // false: it runs
	};

	// Queued jobs that start before `id`: a better lane first, then the older one. 0 when it runs or is first, -1 when unknown.
	inline int WaitingAhead(const std::vector<WaitingQueueEntry>& active, std::uint64_t id)
	{
		const auto mine = std::find_if(active.begin(), active.end(), [id](const WaitingQueueEntry& entry) { return (entry.id == id); });
		if (mine == active.end())
			return -1;
		if (!mine->queued)
			return 0;
		int ahead = 0;
		for (const WaitingQueueEntry& other : active)
		{
			if (!other.queued || other.id == id)
				continue;
			if (other.laneRank < mine->laneRank || (other.laneRank == mine->laneRank && (other.queuedAt < mine->queuedAt || (other.queuedAt == mine->queuedAt && other.id < id))))
				++ahead;
		}
		return ahead;
	}
}

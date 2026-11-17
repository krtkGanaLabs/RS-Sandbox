#pragma once

#include <map>
#include <string>
#include <vector>

namespace redsquirrel
{
	// The bookkeeping of the agent.copy action, without any UI: every copy the action asks for ends in the clipboard ("ok") or in an
	// explicit reason ("failed:<reason>"), never in silence. A copy is Asked (the command is queued), then its answer Arrives
	// (the clipboard is written, maybe retried), then it is Done or Failed. A copy that is not answered in time Expires.
	class AgentCopyLedger
	{
	public:
		enum class Stage { Asked, Writing, Done, Failed };

		struct Entry
		{
			Stage stage = Stage::Asked;
			double since = 0.0;
			std::string reason;
		};

		void Begin(const std::string& key, double now)
		{
			Entry& entry = entries_[key];
			entry = Entry();
			entry.since = now;
			last_ = "waiting";
		}

		// The answer of the command. Only a copy that is still Asked takes it (a second answer for the same key is ignored).
		bool Arrived(const std::string& key, bool ok, const std::string& error, double now)
		{
			const auto found = entries_.find(key);
			if (found == entries_.end() || found->second.stage != Stage::Asked)
				return false;
			if (ok)
			{
				found->second.stage = Stage::Writing;
				found->second.since = now;
			}
			else
				Fail(found->second, "the context command failed: " + (error.empty() ? std::string("no reason given") : error));
			return true;
		}

		// The clipboard took the text (or did not, after every try).
		void Written(const std::string& key, bool taken, const std::string& reason = std::string())
		{
			const auto found = entries_.find(key);
			if (found == entries_.end() || found->second.stage == Stage::Done || found->second.stage == Stage::Failed)
				return;
			if (taken)
			{
				found->second.stage = Stage::Done;
				last_ = "ok";
			}
			else
				Fail(found->second, reason.empty() ? std::string("the clipboard stayed busy") : reason);
		}

		// A newer copy was asked before this one was written: this one is over without touching the clipboard or the last result.
		void Superseded(const std::string& key)
		{
			const auto found = entries_.find(key);
			if (found != entries_.end() && (found->second.stage == Stage::Asked || found->second.stage == Stage::Writing))
				found->second.stage = Stage::Done;
		}

		// Copies that wait for their answer longer than `seconds`; they are failed and their keys returned (for the log).
		std::vector<std::string> Expire(double now, double seconds)
		{
			std::vector<std::string> expired;
			for (auto& [key, entry] : entries_)
				if (entry.stage == Stage::Asked && now - entry.since > seconds)
				{
					Fail(entry, "no answer after " + std::to_string(static_cast<int>(seconds)) + " s (the request queue is busy)");
					expired.push_back(key);
				}
			return expired;
		}

		// "", "waiting", "ok" or "failed:<reason>": for the state agent_copy_last.
		const std::string& Last() const { return last_; }
		bool Pending() const
		{
			for (const auto& [key, entry] : entries_)
				if (entry.stage == Stage::Asked || entry.stage == Stage::Writing)
					return true;
			return false;
		}
		const Entry* Find(const std::string& key) const
		{
			const auto found = entries_.find(key);
			return found == entries_.end() ? nullptr : &found->second;
		}

	private:
		void Fail(Entry& entry, const std::string& reason)
		{
			entry.stage = Stage::Failed;
			entry.reason = reason;
			last_ = "failed:" + reason;
		}

		std::map<std::string, Entry> entries_;
		std::string last_;
	};
}

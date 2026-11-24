#include "RedSquirrelIntegrationVerified.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		constexpr std::size_t kRunsKept = 50;

		std::string Text(const Json& object, const char* key)
		{
			const auto found = object.find(key);
			return ((found != object.end() && found->is_string()) ? found->get<std::string>() : std::string());
		}
	}

	std::string PlaybookVersionOf(const std::string& flowXml)
	{
		std::string text = flowXml;
		const std::size_t open = text.find("<layout>");
		const std::size_t close = text.find("</layout>");
		if (open != std::string::npos && close != std::string::npos && close > open)
			text.erase(open, close + 9 - open);
		std::uint64_t hash = 1469598103934665603ull;   // FNV-1a, 64 bit
		for (const unsigned char character : text)
		{
			hash ^= character;
			hash *= 1099511628211ull;
		}
		char version[24];
		std::snprintf(version, sizeof(version), "%016llx", static_cast<unsigned long long>(hash));
		return version;
	}

	void VerifiedPlaybooks::RecordRun(const std::string& playbook, const PlaybookRun& run)
	{
		std::vector<PlaybookRun>& runs = records[playbook].runs;
		runs.push_back(run);
		if (runs.size() > kRunsKept)
			runs.erase(runs.begin(), runs.begin() + static_cast<std::ptrdiff_t>(runs.size() - kRunsKept));
	}

	bool VerifiedPlaybooks::Approve(const std::string& playbook, const std::string& version, const std::string& person, const std::string& at, std::string& problem)
	{
		if (playbook.empty() || version.empty())
		{
			problem = "the playbook and its version must be named";
			return false;
		}
		if (person.empty())
		{
			problem = "a person has to approve it";
			return false;
		}
		std::vector<PlaybookApproval>& approvals = records[playbook].approvals;
		approvals.erase(std::remove_if(approvals.begin(), approvals.end(), [&version](const PlaybookApproval& each) { return (each.version == version); }), approvals.end());
		approvals.push_back({ version, person, at });
		problem.clear();
		return true;
	}

	void VerifiedPlaybooks::Withdraw(const std::string& playbook, const std::string& version)
	{
		const auto found = records.find(playbook);
		if (found == records.end())
			return;
		std::vector<PlaybookApproval>& approvals = found->second.approvals;
		approvals.erase(std::remove_if(approvals.begin(), approvals.end(), [&version](const PlaybookApproval& each) { return (each.version == version); }), approvals.end());
	}

	VerifiedStatus VerifiedPlaybooks::Status(const std::string& playbook, const std::string& version) const
	{
		VerifiedStatus status;
		const auto found = records.find(playbook);
		if (found == records.end() || version.empty())
		{
			status.reason = "no run of this version";
			return status;
		}
		// The last runs of this version in simulation, newest first, until one is not green.
		bool any = false;
		bool streak = true;
		for (auto run = found->second.runs.rbegin(); run != found->second.runs.rend() && streak; ++run)
		{
			if (run->version != version || !run->simulation)
				continue;
			any = true;
			if (run->green)
				++status.greenInARow;
			else
				streak = false;
		}
		status.approved = std::any_of(found->second.approvals.begin(), found->second.approvals.end(), [&version](const PlaybookApproval& each) { return (each.version == version); });
		if (!any)
			status.reason = "no run of this version";
		else if (status.greenInARow < kGreenRunsNeeded)
			status.reason = std::to_string(status.greenInARow) + " of " + std::to_string(kGreenRunsNeeded) + " green runs in a row";
		else if (!status.approved)
			status.reason = "not approved by a person yet";
		status.verified = (status.greenInARow >= kGreenRunsNeeded && status.approved);
		return status;
	}

	const std::vector<PlaybookRun>& VerifiedPlaybooks::Runs(const std::string& playbook) const
	{
		static const std::vector<PlaybookRun> none;
		const auto found = records.find(playbook);
		return ((found != records.end()) ? found->second.runs : none);
	}

	const std::vector<PlaybookApproval>& VerifiedPlaybooks::Approvals(const std::string& playbook) const
	{
		static const std::vector<PlaybookApproval> none;
		const auto found = records.find(playbook);
		return ((found != records.end()) ? found->second.approvals : none);
	}

	Json VerifiedPlaybooks::ToJson() const
	{
		Json playbooks = Json::object();
		for (const auto& [name, record] : records)
		{
			Json runs = Json::array();
			for (const PlaybookRun& run : record.runs)
				runs.push_back({ { "version", run.version }, { "green", run.green }, { "simulation", run.simulation }, { "at", run.at } });
			Json approvals = Json::array();
			for (const PlaybookApproval& approval : record.approvals)
				approvals.push_back({ { "version", approval.version }, { "by", approval.by }, { "at", approval.at } });
			playbooks[name] = { { "runs", runs }, { "approvals", approvals } };
		}
		return { { "version", 1 }, { "playbooks", playbooks } };
	}

	VerifiedPlaybooks VerifiedPlaybooks::FromJson(const Json& json)
	{
		VerifiedPlaybooks verified;
		if (!json.is_object() || !json.contains("playbooks") || !json["playbooks"].is_object())
			return verified;
		for (const auto& [name, record] : json["playbooks"].items())
		{
			if (!record.is_object())
				continue;
			for (const Json& run : record.value("runs", Json::array()))
				if (run.is_object())
					verified.records[name].runs.push_back({ Text(run, "version"), run.value("green", false), run.value("simulation", true), Text(run, "at") });
			for (const Json& approval : record.value("approvals", Json::array()))
				if (approval.is_object() && !Text(approval, "version").empty() && !Text(approval, "by").empty())
					verified.records[name].approvals.push_back({ Text(approval, "version"), Text(approval, "by"), Text(approval, "at") });
		}
		return verified;
	}
}

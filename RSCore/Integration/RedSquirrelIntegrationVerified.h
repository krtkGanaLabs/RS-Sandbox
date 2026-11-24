#pragma once

#include <map>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// "Verified" playbooks: a playbook becomes Verified once it has run green three times in a row in simulation, all of that
	// version, and a person has approved that version. Any change of the playbook is a new version and starts again. A test step
	// may name a playbook only when it is Verified (RunTestUnit checks). Kept as data here; the page saves it where it likes
	// (ToJson / FromJson) and shows the badge.

	// The version of a playbook: a hash of its XML without the layout, so moving a node does not unverify it.
	// FlowToXml(flow) goes in; the same text always gives the same version.
	std::string PlaybookVersionOf(const std::string& flowXml);

	struct PlaybookRun
	{
		std::string version;
		bool green = false;
		bool simulation = true;   // runs outside simulation do not count
		std::string at;           // a time as text, for the report
	};

	struct PlaybookApproval
	{
		std::string version;
		std::string by;
		std::string at;
	};

	struct VerifiedStatus
	{
		bool verified = false;
		int greenInARow = 0;        // of this version, in simulation
		bool approved = false;      // of this version
		std::string reason;         // why not verified: "2 of 3 green runs", "not approved yet", "no run of this version"
	};

	class VerifiedPlaybooks
	{
	public:
		static constexpr int kGreenRunsNeeded = 3;

		void RecordRun(const std::string& playbook, const PlaybookRun& run);
		// False with the reason when the person is not named or the version is empty. An approval of an older version stays in the
		// record but counts for that version only.
		bool Approve(const std::string& playbook, const std::string& version, const std::string& person, const std::string& at, std::string& problem);
		// Takes the approval of a version back, for example when it was a mistake.
		void Withdraw(const std::string& playbook, const std::string& version);
		VerifiedStatus Status(const std::string& playbook, const std::string& version) const;
		bool IsVerified(const std::string& playbook, const std::string& version) const { return Status(playbook, version).verified; }
		const std::vector<PlaybookRun>& Runs(const std::string& playbook) const;
		const std::vector<PlaybookApproval>& Approvals(const std::string& playbook) const;

		nlohmann::json ToJson() const;
		static VerifiedPlaybooks FromJson(const nlohmann::json& json);

	private:
		struct Record
		{
			std::vector<PlaybookRun> runs;
			std::vector<PlaybookApproval> approvals;
		};
		std::map<std::string, Record> records;
	};
}

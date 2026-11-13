#include "RedSquirrelAdoDemo.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>

namespace redsquirrel::ado
{
	namespace
	{
		const char* const connectionData = R"json({"authenticatedUser":{"providerDisplayName":"Alex Morgan"}})json";

		const char* const activePullRequests = R"json({"value":[{"repository":{"id":"00000000-0000-4000-8000-000000000002","name":"Demo","project":{"id":"00000000-0000-4000-8000-000000000001","name":"Demo"}},"pullRequestId":1174,"status":"active","createdBy":{"displayName":"Sam Rivera"},"creationDate":"2026-11-09T14:53:57.422065Z","title":"(feat) - MotionPlanner - Never export a zero maximum for speed and acceleration","description":" Never export a zero maximum for speed and acceleration\n\nThe story lists the details","sourceRefName":"refs/heads/story/1145-motion-profile-xml-export","targetRefName":"refs/heads/master","mergeStatus":"succeeded","isDraft":false,"reviewers":[{"vote":0,"isRequired":true,"displayName":"Jordan Lee"}],"autoCompleteSetBy":{"displayName":"Sam Rivera"}}],"count":1})json";

		const char* const completedPullRequests = R"json({"value":[{"repository":{"id":"00000000-0000-4000-8000-000000000002","project":{"id":"00000000-0000-4000-8000-000000000001"}},"pullRequestId":1172,"status":"completed","createdBy":{"displayName":"Alex Morgan"},"title":"GripperCommand - Limit commands to supported gripper operations","sourceRefName":"refs/heads/story/1175-gripper-commands","targetRefName":"refs/heads/master","mergeStatus":"succeeded","isDraft":false,"reviewers":[{"vote":10,"isRequired":true,"displayName":"Jordan Lee"}]}],"count":1})json";

		// ADO's own threads as they come, plus one made-up open thread from a person on a line.
		const char* const threads1174 = R"json({"value":[{"id":6678,"threadContext":null,"comments":[{"id":1,"author":{"displayName":"Microsoft.VisualStudio.Services.TFS"},"content":"Sam Rivera set auto-complete","commentType":"system"}],"properties":{"CodeReviewThreadType":{"$type":"System.String","$value":"AutoCompleteUpdate"}},"isDeleted":false},{"id":7001,"status":"active","threadContext":{"filePath":"/src/planner/MotionPlanner.cpp","rightFileStart":{"line":42,"offset":1}},"comments":[{"id":1,"author":{"displayName":"Jordan Lee"},"content":"Demo comment: should a zero maximum log a warning before it is replaced?","commentType":"text"},{"id":2,"parentCommentId":1,"author":{"displayName":"Sam Rivera"},"content":"Demo reply: good catch, adding it.","commentType":"text"}],"isDeleted":false},{"id":7002,"status":"fixed","threadContext":{"filePath":"/src/planner/MotionPlanner.h","leftFileStart":{"line":17,"offset":1}},"comments":[{"id":1,"author":{"displayName":"Jordan Lee"},"content":"Demo comment: rename to maxDeceleration.","commentType":"text"}],"isDeleted":false},{"id":7003,"status":"active","comments":[{"id":1,"author":{"displayName":"Someone"},"content":"deleted","commentType":"text"}],"isDeleted":true}],"count":4})json";

		const char* const policies1174 = R"json({"value":[{"configuration":{"isEnabled":true,"isBlocking":true,"isDeleted":false,"settings":{},"type":{"displayName":"Work item linking"}},"status":"approved"},{"configuration":{"isEnabled":true,"isBlocking":true,"isDeleted":false,"settings":{},"type":{"displayName":"Comment requirements"}},"status":"approved"},{"configuration":{"isEnabled":true,"isBlocking":true,"isDeleted":false,"settings":{"allowSquash":true},"type":{"displayName":"Require a merge strategy"}},"status":"approved"},{"configuration":{"isEnabled":true,"isBlocking":true,"isDeleted":false,"settings":{"buildDefinitionId":18,"displayName":"CI build (required)"},"type":{"displayName":"Build"}},"status":"approved"},{"configuration":{"isEnabled":true,"isBlocking":true,"isDeleted":false,"settings":{"minimumApproverCount":1},"type":{"displayName":"Minimum number of reviewers"}},"status":"queued"}],"count":5})json";

		const char* const workItems1174 = R"json({"count":1,"value":[{"id":"1145","url":"https://dev.azure.com/Contoso-DevOps/_apis/wit/workItems/1145"}]})json";

		const char* const board = R"json({"name":"Stories","columns":[{"name":"New","columnType":"incoming"},{"name":"Active","columnType":"inProgress"},{"name":"Resolved","columnType":"inProgress"},{"name":"Closed","columnType":"outgoing"}]})json";

		const char* const backlog = R"json({"workItems":[{"target":{"id":1145}},{"target":{"id":1175}},{"target":{"id":1180}},{"target":{"id":1181}}]})json";

		const char* const workItems = R"json({"count":4,"value":[
{"id":1145,"fields":{"System.WorkItemType":"User Story","System.State":"Active","System.BoardColumn":"Active","System.IterationPath":"Demo","System.Title":"Motion profile - Improve the planner XML export","System.AssignedTo":{"displayName":"Sam Rivera"},"Microsoft.VSTS.Common.Priority":2,"System.Description":"<p>Demo text: the export writes a zero maximum for velocity, acceleration and deceleration.</p><h2>Scope</h2><h3>Included</h3><ul><li>Never export 0 as a maximum in PlannerXmlExport</li><li>Warn in the log when MotionProfile has no maximum</li></ul>","Microsoft.VSTS.Common.AcceptanceCriteria":"<ul><li>WriteLimits writes the axis limit when the profile gives 0</li><li>Tests added or updated</li><li>No performance regression</li></ul>"},"relations":[{"rel":"ArtifactLink","url":"vstfs:///Git/PullRequestId/00000000-0000-4000-8000-000000000001%2F00000000-0000-4000-8000-000000000002%2F1174"}]},
{"id":1175,"fields":{"System.WorkItemType":"User Story","System.State":"Closed","System.BoardColumn":"Closed","System.IterationPath":"Demo","System.Title":"GripperCommand - Limit commands to supported gripper operations","System.AssignedTo":{"displayName":"Alex Morgan"},"System.Parent":76,"Microsoft.VSTS.Common.Priority":2,"System.Description":"<h3> </h3><div style=\"font-family:'Segoe UI';font-size:14px;font-weight:400;\"><h2><span>&#127919; Goal</span> </h2><span></span><p><span>Only allow commands in </span><code><span>GripperCommand</span></code><span> that are actually supported by the selected gripper.</span> </p><span></span><h2><span>&#129513; Scope</span> </h2><span></span><h3><span>Included</span> </h3><span></span><ul><span></span><li><span>Determine the commands supported by the selected gripper.</span> </li><span></span><li><span>Only show supported commands in the </span><code><span>GripperCommand</span></code><span> command selection.</span> </li><span></span> </ul><span></span><p>A vacuum gripper may only support:</p><ul><li><code><span>Off</span></code> </li><li><code><span>Grip</span></code> </li><li><code><span>Release</span></code> </li></ul></div><ul><li> </li> </ul>","Microsoft.VSTS.Common.AcceptanceCriteria":"<ul><li>Implementation complete </li><li>No performance regression </li><li>Tests added or updated </li><li>Other: </li> </ul>"},"relations":[{"rel":"System.LinkTypes.Hierarchy-Reverse","url":"https://dev.azure.com/Contoso-DevOps/00000000-0000-4000-8000-000000000001/_apis/wit/workItems/76"},{"rel":"ArtifactLink","url":"vstfs:///Git/PullRequestId/00000000-0000-4000-8000-000000000001%2F00000000-0000-4000-8000-000000000002%2F1172"},{"rel":"ArtifactLink","url":"vstfs:///Git/Commit/00000000-0000-4000-8000-000000000001%2f00000000-0000-4000-8000-000000000002%2f0123456789abcdef0123456789abcdef01234567"}]},
{"id":1180,"fields":{"System.WorkItemType":"User Story","System.State":"New","System.Tags":"ToDescribe","System.BoardColumn":"New","System.IterationPath":"Demo","System.Title":"Demo story: a new story waiting on the board","Microsoft.VSTS.Common.Priority":3,"System.Description":"<p>Made up for the demo board.</p>"}},
{"id":1181,"fields":{"System.WorkItemType":"Bug","System.State":"Active","System.BoardColumn":"Active","System.IterationPath":"Demo","System.Title":"Demo story: a bug being worked on","System.AssignedTo":{"displayName":"Alex Morgan"},"Microsoft.VSTS.Common.Priority":1,"System.Description":"<p>Made up for the demo board.</p>"}}
]})json";
	}

	AdoTarget DemoTarget()
	{
		return { "Contoso-DevOps", "Demo", "Demo" };
	}

	AdoFetch DemoFetch()
	{
		const AdoTarget target = DemoTarget();
		const std::string projectId = "00000000-0000-4000-8000-000000000001";
		const std::string team = DefaultTeam(target);
		const std::map<std::string, std::string> replies = {
			{ ConnectionDataUrl(target), connectionData },
			{ ActivePullRequestsUrl(target), activePullRequests },
			{ CompletedPullRequestsUrl(target, 20), completedPullRequests },
			{ PullRequestUrl(target, 1174), activePullRequests },
			{ PullRequestsForBranchUrl(target, "story/1145-motion-profile-xml-export"), activePullRequests },
			{ ThreadsUrl(target, 1174), threads1174 },
			{ PolicyEvaluationsUrl(target, projectId, 1174), policies1174 },
			{ PullRequestWorkItemsUrl(target, 1174), workItems1174 },
			{ BoardUrl(target, team), board },
			{ BacklogItemsUrl(target, team), backlog },
			{ WorkItemsUrl(target, { 1145, 1175, 1180, 1181 }), workItems },
			{ WorkItemsUrl(target, { 1145 }), workItems },   // LoadMergeView asks for the linked story alone
		};
		return [replies](const std::string& url)
		{
			const auto found = replies.find(url);
			return found == replies.end() ? FetchReply{ 404, {}, {} } : FetchReply{ 200, found->second, {} };
		};
	}

	AdoSnapshot DemoSnapshot()
	{
		return SyncOnce(DemoTarget(), {}, DemoFetch(), {});
	}

	std::string RecordedFileName(const std::string& url)
	{
		const std::size_t schemeEnd = url.find("://");
		const std::size_t pathStart = url.find('/', schemeEnd == std::string::npos ? 0 : schemeEnd + 3);
		if (pathStart == std::string::npos)
			return {};
		const std::size_t queryStart = url.find('?', pathStart);
		const std::string path = url.substr(pathStart, queryStart == std::string::npos ? std::string::npos : queryStart - pathStart);

		// The last two parts of the path, readable: letters, digits, '.', '-' kept, anything else '_'.
		const std::size_t lastSlash = path.find_last_of('/');
		const std::size_t previousSlash = lastSlash == std::string::npos || lastSlash == 0 ? std::string::npos : path.find_last_of('/', lastSlash - 1);
		std::string readable = path.substr(previousSlash == std::string::npos ? 0 : previousSlash + 1);
		for (char& letter : readable)
			if (!std::isalnum(static_cast<unsigned char>(letter)) && letter != '.' && letter != '-')
				letter = '_';
		while (!readable.empty() && readable.front() == '_')
			readable.erase(0, 1);
		if (readable.size() > 40)
			readable.resize(40);

		// FNV-1a 64 of the whole address tells apart the addresses that share their last parts.
		std::uint64_t hash = 14695981039346656037ull;
		for (const unsigned char letter : url)
		{
			hash ^= letter;
			hash *= 1099511628211ull;
		}
		char hex[17];
		std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
		return readable + "-" + std::string(hex, 12);
	}

	AdoFetch RecordedFetch(const std::filesystem::path& folder)
	{
		return [folder](const std::string& url)
		{
			const std::string name = RecordedFileName(url);
			if (name.empty())
				return FetchReply{ 404, {}, {} };
			std::ifstream file(folder / name, std::ios::binary);
			if (!file)
				return FetchReply{ 404, {}, {} };
			std::ostringstream text;
			text << file.rdbuf();
			return FetchReply{ 200, text.str(), {} };
		};
	}
}

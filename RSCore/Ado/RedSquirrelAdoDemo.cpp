#include "RedSquirrelAdoDemo.h"

#include <map>

namespace redsquirrel::ado
{
	namespace
	{
		const char* const connectionData = R"json({"authenticatedUser":{"providerDisplayName":"Karthik Krishnan"}})json";

		const char* const activePullRequests = R"json({"value":[{"repository":{"id":"f9e17f0e-f9d0-4ca4-852e-693346c4599d","name":"APACE","project":{"id":"4e41f8cd-3329-4251-b5ba-119748e2d6cb","name":"APACE"}},"pullRequestId":1174,"status":"active","createdBy":{"displayName":"Maitrai Basak"},"creationDate":"2026-11-09T14:53:57.422065Z","title":"(feat) - SmartTimePlanner - Ensure  Max for Velocity, Acceleration and Deceleration are not 0 and other improvements","description":" Ensure  Max for Velocity, Acceleration and Deceleration are not 0 and other improvements\n\nOther improvements are mentioned in the user story","sourceRefName":"refs/heads/story/1145-time-profile-improve-smartplanner-xml-export","targetRefName":"refs/heads/master","mergeStatus":"succeeded","isDraft":false,"reviewers":[{"vote":0,"isRequired":true,"displayName":"Josef Adam"}],"autoCompleteSetBy":{"displayName":"Maitrai Basak"}}],"count":1})json";

		const char* const completedPullRequests = R"json({"value":[{"repository":{"id":"f9e17f0e-f9d0-4ca4-852e-693346c4599d","project":{"id":"4e41f8cd-3329-4251-b5ba-119748e2d6cb"}},"pullRequestId":1172,"status":"completed","createdBy":{"displayName":"Karthik Krishnan"},"title":"NodeValveCmd - Limit commands to supported valve operations","sourceRefName":"refs/heads/story/1175-valve-commands","targetRefName":"refs/heads/master","mergeStatus":"succeeded","isDraft":false,"reviewers":[{"vote":10,"isRequired":true,"displayName":"Josef Adam"}]}],"count":1})json";

		// ADO's own threads as they come, plus one made-up open thread from a person on a line.
		const char* const threads1174 = R"json({"value":[{"id":6678,"threadContext":null,"comments":[{"id":1,"author":{"displayName":"Microsoft.VisualStudio.Services.TFS"},"content":"Maitrai Basak set auto-complete","commentType":"system"}],"properties":{"CodeReviewThreadType":{"$type":"System.String","$value":"AutoCompleteUpdate"}},"isDeleted":false},{"id":7001,"status":"active","threadContext":{"filePath":"/APACE/TimeProfiler/SmartTimePlanner.cpp","rightFileStart":{"line":42,"offset":1}},"comments":[{"id":1,"author":{"displayName":"Josef Adam"},"content":"Demo comment: should a zero maximum log a warning before it is replaced?","commentType":"text"},{"id":2,"parentCommentId":1,"author":{"displayName":"Maitrai Basak"},"content":"Demo reply: good catch, adding it.","commentType":"text"}],"isDeleted":false},{"id":7002,"status":"fixed","threadContext":{"filePath":"/APACE/TimeProfiler/SmartTimePlanner.h","leftFileStart":{"line":17,"offset":1}},"comments":[{"id":1,"author":{"displayName":"Josef Adam"},"content":"Demo comment: rename to maxDeceleration.","commentType":"text"}],"isDeleted":false},{"id":7003,"status":"active","comments":[{"id":1,"author":{"displayName":"Someone"},"content":"deleted","commentType":"text"}],"isDeleted":true}],"count":4})json";

		const char* const policies1174 = R"json({"value":[{"configuration":{"isEnabled":true,"isBlocking":true,"isDeleted":false,"settings":{},"type":{"displayName":"Work item linking"}},"status":"approved"},{"configuration":{"isEnabled":true,"isBlocking":true,"isDeleted":false,"settings":{},"type":{"displayName":"Comment requirements"}},"status":"approved"},{"configuration":{"isEnabled":true,"isBlocking":true,"isDeleted":false,"settings":{"allowSquash":true},"type":{"displayName":"Require a merge strategy"}},"status":"approved"},{"configuration":{"isEnabled":true,"isBlocking":true,"isDeleted":false,"settings":{"buildDefinitionId":18,"displayName":"CI build (required)"},"type":{"displayName":"Build"}},"status":"approved"},{"configuration":{"isEnabled":true,"isBlocking":true,"isDeleted":false,"settings":{"minimumApproverCount":1},"type":{"displayName":"Minimum number of reviewers"}},"status":"queued"}],"count":5})json";

		const char* const workItems1174 = R"json({"count":1,"value":[{"id":"1145","url":"https://dev.azure.com/AMICRA-DevOps/_apis/wit/workItems/1145"}]})json";

		const char* const board = R"json({"name":"Stories","columns":[{"name":"New","columnType":"incoming"},{"name":"Active","columnType":"inProgress"},{"name":"Resolved","columnType":"inProgress"},{"name":"Closed","columnType":"outgoing"}]})json";

		const char* const backlog = R"json({"workItems":[{"target":{"id":1145}},{"target":{"id":1175}},{"target":{"id":1180}},{"target":{"id":1181}}]})json";

		const char* const workItems = R"json({"count":4,"value":[
{"id":1145,"fields":{"System.WorkItemType":"User Story","System.State":"Active","System.BoardColumn":"Active","System.IterationPath":"APACE","System.Title":"Time profile - Improve SmartPlanner XML export","System.AssignedTo":{"displayName":"Maitrai Basak"},"Microsoft.VSTS.Common.Priority":2,"System.Description":"<p>Demo text: the export writes a zero maximum for velocity, acceleration and deceleration.</p><h2>Scope</h2><h3>Included</h3><ul><li>Never export 0 as a maximum in SmartPlannerXmlExport</li><li>Warn in the log when TimeProfile has no maximum</li></ul>","Microsoft.VSTS.Common.AcceptanceCriteria":"<ul><li>WriteMaxima writes the axis limit when the profile gives 0</li><li>Tests added or updated</li><li>No performance regression</li></ul>"},"relations":[{"rel":"ArtifactLink","url":"vstfs:///Git/PullRequestId/4e41f8cd-3329-4251-b5ba-119748e2d6cb%2Ff9e17f0e-f9d0-4ca4-852e-693346c4599d%2F1174"}]},
{"id":1175,"fields":{"System.WorkItemType":"User Story","System.State":"Closed","System.BoardColumn":"Closed","System.IterationPath":"APACE","System.Title":"NodeValveCmd - Limit commands to supported valve operations","System.AssignedTo":{"displayName":"Karthik Krishnan"},"System.Parent":76,"Microsoft.VSTS.Common.Priority":2,"System.Description":"<h3> </h3><div style=\"font-family:'Segoe UI';font-size:14px;font-weight:400;\"><h2><span>&#127919; Goal</span> </h2><span></span><p><span>Only allow commands in </span><code><span>NodeValveCmd</span></code><span> that are actually supported by the selected valve.</span> </p><span></span><h2><span>&#129513; Scope</span> </h2><span></span><h3><span>Included</span> </h3><span></span><ul><span></span><li><span>Determine the commands supported by the selected valve.</span> </li><span></span><li><span>Only show supported commands in the </span><code><span>NodeValveCmd</span></code><span> command selection.</span> </li><span></span> </ul><span></span><p>An Air valve may only support:</p><ul><li><code><span>Off</span></code> </li><li><code><span>Air On</span></code> </li><li><code><span>Air Pulse</span></code> </li></ul></div><ul><li> </li> </ul>","Microsoft.VSTS.Common.AcceptanceCriteria":"<ul><li>Implementation complete </li><li>No performance regression </li><li>Tests added or updated </li><li>Other: </li> </ul>"},"relations":[{"rel":"System.LinkTypes.Hierarchy-Reverse","url":"https://dev.azure.com/AMICRA-DevOps/4e41f8cd-3329-4251-b5ba-119748e2d6cb/_apis/wit/workItems/76"},{"rel":"ArtifactLink","url":"vstfs:///Git/PullRequestId/4e41f8cd-3329-4251-b5ba-119748e2d6cb%2Ff9e17f0e-f9d0-4ca4-852e-693346c4599d%2F1172"},{"rel":"ArtifactLink","url":"vstfs:///Git/Commit/4e41f8cd-3329-4251-b5ba-119748e2d6cb%2ff9e17f0e-f9d0-4ca4-852e-693346c4599d%2f78b54d298722a53fa287527abee6e579e69f2afa"}]},
{"id":1180,"fields":{"System.WorkItemType":"User Story","System.State":"New","System.BoardColumn":"New","System.IterationPath":"APACE","System.Title":"Demo story: a new story waiting on the board","Microsoft.VSTS.Common.Priority":3,"System.Description":"<p>Made up for the demo board.</p>"}},
{"id":1181,"fields":{"System.WorkItemType":"Bug","System.State":"Active","System.BoardColumn":"Active","System.IterationPath":"APACE","System.Title":"Demo story: a bug being worked on","System.AssignedTo":{"displayName":"Karthik Krishnan"},"Microsoft.VSTS.Common.Priority":1,"System.Description":"<p>Made up for the demo board.</p>"}}
]})json";
	}

	AdoTarget DemoTarget()
	{
		return { "AMICRA-DevOps", "APACE", "APACE" };
	}

	AdoFetch DemoFetch()
	{
		const AdoTarget target = DemoTarget();
		const std::string projectId = "4e41f8cd-3329-4251-b5ba-119748e2d6cb";
		const std::string team = DefaultTeam(target);
		const std::map<std::string, std::string> replies = {
			{ ConnectionDataUrl(target), connectionData },
			{ ActivePullRequestsUrl(target), activePullRequests },
			{ CompletedPullRequestsUrl(target, 20), completedPullRequests },
			{ PullRequestUrl(target, 1174), activePullRequests },
			{ PullRequestsForBranchUrl(target, "story/1145-time-profile-improve-smartplanner-xml-export"), activePullRequests },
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
}

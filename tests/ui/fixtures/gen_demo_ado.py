#!/usr/bin/env python3
"""Makes tests/ui/fixtures/demo_ado: the recorded Azure DevOps replies that describe the demo repository (demo_repo.sh).
Same file naming as RecordedFileName in RedSquirrelAdoDemo.cpp. Run: python3 gen_demo_ado.py   (rewrites demo_ado)."""
import json, os, re, shutil, urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "demo_ado")
BASE = "https://dev.azure.com/Contoso-DevOps/Demo/_apis/"
REPO = BASE + "git/repositories/Demo/"
API = "api-version=7.1"
PROJECT = "00000000-0000-4000-8000-000000000001"
REPOID = "00000000-0000-4000-8000-000000000002"


def enc(text):
    return urllib.parse.quote(text, safe="-_.~")


def name(url):
    path = re.sub(r"^[a-z]+://[^/]*", "", url).split("?")[0]
    parts = path.split("/")
    readable = "/".join(parts[-2:]) if len(parts) > 2 else path.lstrip("/")
    readable = re.sub(r"[^A-Za-z0-9.\-]", "_", readable).lstrip("_")[:40]
    h = 14695981039346656037
    for b in url.encode():
        h = ((h ^ b) * 1099511628211) % (1 << 64)
    return readable + "-" + ("%016x" % h)[:12]


def write(url, data):
    with open(os.path.join(OUT, name(url)), "w", newline="\n") as f:
        json.dump(data, f, indent=1, ensure_ascii=False)
        f.write("\n")


def pr(pid, status, author, title, desc, branch, draft, reviewers, merge="succeeded", created="2026-11-16T10:00:00.000Z", closed=None):
    item = {"repository": {"id": REPOID, "name": "Demo", "project": {"id": PROJECT, "name": "Demo"}},
            "pullRequestId": pid, "status": status, "createdBy": {"displayName": author}, "creationDate": created,
            "title": title, "description": desc, "sourceRefName": "refs/heads/" + branch,
            "targetRefName": "refs/heads/master", "mergeStatus": merge, "isDraft": draft,
            "reviewers": [{"vote": v, "isRequired": r, "displayName": n} for (n, v, r) in reviewers]}
    if closed:
        item["closedDate"] = closed
    return item


def policies(states):
    names = [("Work item linking", {}), ("Comment requirements", {}),
             ("Build", {"buildDefinitionId": 18, "displayName": "CI build (required)"}),
             ("Minimum number of reviewers", {"minimumApproverCount": 1})]
    value = [{"configuration": {"isEnabled": True, "isBlocking": True, "isDeleted": False, "settings": s,
                                "type": {"displayName": n}}, "status": st} for (n, s), st in zip(names, states)]
    return {"value": value, "count": len(value)}


def story(wid, kind, state, title, text, criteria, pid, assigned, tags=None):
    fields = {"System.WorkItemType": kind, "System.State": state, "System.BoardColumn": state,
              "System.IterationPath": "Demo\\Sprint 14", "System.Title": title,
              "Microsoft.VSTS.Common.Priority": 2, "System.Description": text,
              "Microsoft.VSTS.Common.AcceptanceCriteria": criteria}
    if tags:
        fields["System.Tags"] = tags
    if assigned:
        fields["System.AssignedTo"] = {"displayName": assigned}
    item = {"id": wid, "fields": fields}
    if pid:
        item["relations"] = [{"rel": "ArtifactLink", "url": "vstfs:///Git/PullRequestId/%s%%2F%s%%2F%d" % (PROJECT, REPOID, pid)}]
    return item


def sysThread(tid, text="created the pull request"):
    return {"id": tid, "threadContext": None, "comments": [{"id": 1, "author": {"displayName": "Microsoft.VisualStudio.Services.TFS"},
            "content": text, "commentType": "system"}],
            "properties": {"CodeReviewThreadType": {"$type": "System.String", "$value": "RefUpdate"}}, "isDeleted": False}


def lineThread(tid, status, path, line, who, text, replies=()):
    comments = [{"id": 1, "author": {"displayName": who}, "content": text, "commentType": "text"}]
    for index, (reply_who, reply_text) in enumerate(replies, start=2):
        comments.append({"id": index, "parentCommentId": 1, "author": {"displayName": reply_who}, "content": reply_text, "commentType": "text"})
    return {"id": tid, "status": status, "threadContext": {"filePath": path, "rightFileStart": {"line": line, "offset": 1}},
            "comments": comments, "isDeleted": False}


prs = [
    pr(1174, "active", "Alex Morgan", "(feat) - Axis - Limit the axis target",
       "Axis::Move takes the limits now: the target is clamped to them and a move beyond the hard stop is refused with a message in the log.\n\n"
       "Tested: clamp to the given limits, refuse beyond the hard stop.",
       "story/1145-axis-limits", False, [("Sam Rivera", 0, True), ("Jordan Lee", 10, False)], created="2026-11-16T10:30:00.000Z"),
    pr(1172, "active", "Sam Rivera", "(feat) - Planner - Export a motion profile as XML",
       "ProfileToXml writes the ramp and hold time of a profile for the motion export.",
       "story/1172-planner-profile", False, [("Priya Nair", 0, True), ("Alex Morgan", 5, False)], created="2026-11-13T10:30:00.000Z"),
    pr(1173, "completed", "Robin Chen", "(refactor) - Calc - Remove the Erase button",
       "The Erase button is not used any more. Its handler is removed.",
       "bugfix/1173-remove-erase", False, [("Alex Morgan", 10, True)], created="2026-11-17T09:00:00.000Z", closed="2026-11-18T09:00:00.000Z"),
]
by_id = {p["pullRequestId"]: p for p in prs}

items = {
    1145: story(1145, "User Story", "Active", "Limit the axis target",
                "<p>An axis target outside the limits must not drive the axis out of its range.</p><h2>Scope</h2><h3>Included</h3><ul><li>Axis::Move gets the limits as a parameter</li><li>A target beyond the hard stop is refused and logged</li></ul>",
                "<ul><li>The target is clamped to the limits.</li><li>A move beyond the limit is refused.</li><li>Tests added or updated</li></ul>", 1174, "Alex Morgan"),
    1172: story(1172, "User Story", "Active", "Export a motion profile as XML",
                "<p>The motion export needs the planner profile as XML.</p><h2>Scope</h2><h3>Included</h3><ul><li>Ramp and hold time in one element</li></ul>",
                "<ul><li>The XML has the ramp time.</li><li>The XML has the hold time.</li><li>Tests added or updated</li></ul>", 1172, "Sam Rivera"),
    1173: story(1173, "Bug", "Closed", "The Erase button does nothing",
                "<p>The Erase button on the calculator display has no effect and confuses users.</p>",
                "<ul><li>The button and its handler are removed.</li></ul>", 1173, "Robin Chen"),
    1180: story(1180, "User Story", "New", "Demo story: a new story waiting on the board",
                "<p>Demo text: nobody works on this one yet.</p>", "", None, None, tags="ToDescribe"),
}
statuses = {1174: ["approved", "queued", "approved", "queued"], 1172: ["approved", "approved", "rejected", "queued"],
            1173: ["approved"] * 4}
threads = {
    1174: [sysThread(8801),
           lineThread(7801, "active", "/src/Axis.cpp", 17, "Sam Rivera", "Should the refusal also log the requested target?"),
           lineThread(7802, "fixed", "/src/AxisTest.cpp", 30, "Jordan Lee", "Please add a test for the hard stop.",
                      replies=[("Alex Morgan", "Good catch, added RefusesAMoveBeyondTheHardStop.")])],
    1172: [sysThread(8802),
           lineThread(7803, "active", "/src/planner/Profile.cpp", 17, "Priya Nair", "Use a fixed number of digits for the numbers, std::to_string differs per locale.")],
    1173: [sysThread(8803), sysThread(8804, "completed the pull request")],
}
board_url = "https://dev.azure.com/Contoso-DevOps/Demo/Demo%20Team/_apis/work/boards/Stories?" + API
backlog_url = "https://dev.azure.com/Contoso-DevOps/Demo/Demo%20Team/_apis/work/backlogs/Microsoft.RequirementCategory/workItems?" + API


def main():
    os.makedirs(OUT, exist_ok=True)
    for old in os.listdir(OUT):
        os.remove(os.path.join(OUT, old))
    write("https://dev.azure.com/Contoso-DevOps/_apis/connectionData?api-version=7.1-preview",
          {"authenticatedUser": {"providerDisplayName": "Alex Morgan"}})
    write(board_url, {"name": "Stories", "columns": [{"name": "New", "columnType": "incoming"}, {"name": "Active", "columnType": "inProgress"},
                                                   {"name": "Resolved", "columnType": "inProgress"}, {"name": "Closed", "columnType": "outgoing"}]})
    write(backlog_url, {"workItems": [{"target": {"id": i}} for i in (1145, 1172, 1173, 1180)]})
    active = [by_id[1174], by_id[1172]]
    write(REPO + "pullrequests?searchCriteria.status=active&$top=100&" + API, {"value": active, "count": len(active)})
    write(REPO + "pullrequests?searchCriteria.status=completed&$top=20&" + API, {"value": [by_id[1173]], "count": 1})
    for p in prs:
        pid = p["pullRequestId"]
        ref = p["sourceRefName"]
        status = p["status"]
        write(REPO + "pullrequests?searchCriteria.status=active&searchCriteria.sourceRefName=" + enc(ref) + "&" + API,
              {"value": [p] if status == "active" else [], "count": 1 if status == "active" else 0})
        write(REPO + "pullrequests/%d?%s" % (pid, API), {"value": [p], "count": 1})
        write(REPO + "pullRequests/%d/threads?%s" % (pid, API), {"value": threads[pid], "count": len(threads[pid])})
        write(REPO + "pullRequests/%d/workitems?%s" % (pid, API),
              {"count": 1, "value": [{"id": str(1145 if pid == 1174 else pid),
                                      "url": "https://dev.azure.com/Contoso-DevOps/_apis/wit/workItems/%d" % (1145 if pid == 1174 else pid)}]})
        write(BASE + "policy/evaluations?artifactId=" + enc("vstfs:///CodeReview/CodeReviewId/%s/%d" % (PROJECT, pid)) + "&api-version=7.1-preview.1",
              policies(statuses[pid]))
    for wid, item in items.items():
        write(BASE + "wit/workitems?ids=%d&$expand=all&%s" % (wid, API), {"count": 1, "value": [item]})
    write(BASE + "wit/workitems?ids=1145,1172,1173,1180&$expand=all&" + API, {"count": 4, "value": [items[i] for i in (1145, 1172, 1173, 1180)]})


assert name(REPO + "pullRequests/2105/threads?" + API) == "2105_threads-4cfed87654d7"
main()

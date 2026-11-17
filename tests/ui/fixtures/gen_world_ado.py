#!/usr/bin/env python3
"""Adds the recorded replies of PRs 2106-2108 and 2110 to world_ado (same naming as RecordedFileName in RedSquirrelAdoDemo.cpp)."""
import json, os, re, urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "world_ado")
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


def read(url):
    with open(os.path.join(OUT, name(url))) as f:
        return json.load(f)


def write(url, data):
    with open(os.path.join(OUT, name(url)), "w") as f:
        json.dump(data, f, indent=1, ensure_ascii=False)
        f.write("\n")


def pr(pid, status, author, title, desc, branch, draft, reviewers, merge="succeeded", created="2026-11-12T10:00:00.000Z"):
    item = {"repository": {"id": REPOID, "name": "Demo", "project": {"id": PROJECT, "name": "Demo"}},
            "pullRequestId": pid, "status": status, "createdBy": {"displayName": author}, "creationDate": created,
            "title": title, "description": desc, "sourceRefName": "refs/heads/" + branch,
            "targetRefName": "refs/heads/master", "mergeStatus": merge, "isDraft": draft,
            "reviewers": [{"vote": v, "isRequired": r, "displayName": n} for (n, v, r) in reviewers]}
    return item


def policies(states):
    names = [("Work item linking", {}), ("Comment requirements", {}),
             ("Build", {"buildDefinitionId": 18, "displayName": "CI build (required)"}),
             ("Minimum number of reviewers", {"minimumApproverCount": 1})]
    value = [{"configuration": {"isEnabled": True, "isBlocking": True, "isDeleted": False, "settings": s,
                                "type": {"displayName": n}}, "status": st} for (n, s), st in zip(names, states)]
    return {"value": value, "count": len(value)}


def story(wid, kind, state, title, text, criteria, pid, assigned):
    fields = {"System.WorkItemType": kind, "System.State": state, "System.BoardColumn": state,
              "System.IterationPath": "Demo\\Sprint 14", "System.Title": title,
              "Microsoft.VSTS.Common.Priority": 2, "System.Description": text,
              "Microsoft.VSTS.Common.AcceptanceCriteria": criteria}
    if assigned:
        fields["System.AssignedTo"] = {"displayName": assigned}
    return {"id": wid, "fields": fields, "relations": [{"rel": "ArtifactLink",
            "url": "vstfs:///Git/PullRequestId/%s%%2F%s%%2F%d" % (PROJECT, REPOID, pid)}]}


def sysThread(tid):
    return {"id": tid, "threadContext": None, "comments": [{"id": 1, "author": {"displayName": "Microsoft.VisualStudio.Services.TFS"},
            "content": "created the pull request", "commentType": "system"}],
            "properties": {"CodeReviewThreadType": {"$type": "System.String", "$value": "RefUpdate"}}, "isDeleted": False}


def lineThread(tid, status, path, line, who, text):
    return {"id": tid, "status": status, "threadContext": {"filePath": path, "rightFileStart": {"line": line, "offset": 1}},
            "comments": [{"id": 1, "author": {"displayName": who}, "content": text, "commentType": "text"}], "isDeleted": False}


# Self-check: the scheme reproduces an existing name.
assert name(REPO + "pullRequests/2105/threads?" + API) == "2105_threads-4cfed87654d7", name(REPO + "pullRequests/2105/threads?" + API)

new = [
    pr(2106, "active", "Sam Rivera", "(feat) - Sensor - Debounce the part-present sensor",
       "Ignore sensor flicker shorter than the debounce time.", "story/2106-sensor-debounce", False,
       [("Alex Morgan", 0, True), ("Jordan Lee", 10, False)], created="2026-11-12T13:05:12.200Z"),
    pr(2107, "active", "Alex Morgan", "(feat) - Config - Reload the machine config without a restart",
       "Work in progress: reload the config file while the machine idles.", "feature/2107-config-reload", True,
       [("Jordan Lee", 0, True)], created="2026-11-13T08:30:00.000Z"),
    pr(2108, "completed", "Priya Nair", "(fix) - Log - Rotate the cycle log by size",
       "Start a new log file when the current one is larger than the limit.", "bugfix/2108-log-rotation", False,
       [("Jordan Lee", 10, True), ("Alex Morgan", 10, False)], created="2026-11-05T09:10:00.000Z"),
    pr(2110, "active", "Sam Lee", "Soft limits for the axis",
       "The axis now stops before its mechanical end stops. The soft limits (and the backlash) come from the axis config, "
       "and a move that would end past a limit is refused with a message in the log.\n\n"
       "Tested: a move past the limit is refused, the exact limit still works, and the backlash offset counts.",
       "story/2110-soft-limit", False, [("Robin Chen", 0, True), ("Alex Morgan", 10, False)], created="2026-11-16T10:30:00.000Z"),
]
items = {
    2106: story(2106, "User Story", "Active", "Sensor - Debounce the part-present sensor",
                "<p>Demo text: a flickering sensor starts and stops the cycle.</p><h2>Scope</h2><h3>Included</h3><ul><li>Debounce time per sensor</li><li>Log a flicker</li></ul>",
                "<ul><li>Flicker shorter than the debounce time is ignored</li><li>Tests added or updated</li></ul>", 2106, "Sam Rivera"),
    2107: story(2107, "User Story", "Active", "Config - Reload the machine config without a restart",
                "<p>Demo text: every config change needs a restart of the machine software.</p><h2>Scope</h2><h3>Included</h3><ul><li>Reload while idle</li><li>Keep the old values when the file is broken</li></ul>",
                "<ul><li>Reload only runs while the machine idles</li><li>Broken file keeps the old values</li></ul>", 2107, "Alex Morgan"),
    2108: story(2108, "Bug", "Closed", "Log - The cycle log grows without a limit",
                "<p>Demo text: the log file fills the disk after a few weeks.</p>",
                "<ul><li>A new file starts at the size limit</li><li>Test added</li></ul>", 2108, "Priya Nair"),
    2110: story(2110, "User Story", "Active", "Soft limits for the axis",
                "<p>Demo text: the axis must stop before its mechanical end stops.</p><h2>Scope</h2><h3>Included</h3><ul><li>Soft limits and backlash from the axis config</li><li>A move past a limit is refused with a clear message</li></ul>",
                "<ul><li>A move that ends past a soft limit is refused and logged</li><li>The exact limit is still allowed</li><li>Tests added or updated</li></ul>", 2110, "Sam Lee"),
}

# The lists.
active_url = REPO + "pullrequests?searchCriteria.status=active&$top=100&" + API
data = read(active_url)
data["value"] = [p for p in data["value"] if p["pullRequestId"] < 2106] + [new[0], new[1], new[3]]
data["count"] = len(data["value"])
write(active_url, data)
completed_url = REPO + "pullrequests?searchCriteria.status=completed&$top=20&" + API
data = read(completed_url)
data["value"] = [p for p in data["value"] if p["pullRequestId"] < 2106] + [new[2]]
data["count"] = len(data["value"])
write(completed_url, data)

for p in new:
    pid = p["pullRequestId"]
    branch = p["sourceRefName"][len("refs/heads/"):]
    status = p["status"]
    write(REPO + "pullrequests?searchCriteria.status=active&searchCriteria.sourceRefName=" + enc(p["sourceRefName"]) + "&" + API,
          {"value": [p] if status == "active" else [], "count": 1 if status == "active" else 0})
    write(REPO + "pullrequests/%d?%s" % (pid, API), {"value": [p], "count": 1})
    threads = [sysThread(8700 + pid - 2100)]
    if pid == 2106:
        threads.append(lineThread(7106, "active", "/src/io/Sensor.cpp", 31, "Jordan Lee", "Demo comment: should the debounce time come from the config?"))
    if pid == 2108:
        threads.append(lineThread(7108, "fixed", "/src/common/Logger.cpp", 52, "Alex Morgan", "Demo comment: please close the old file before renaming it."))
    if pid == 2110:
        threads.append(lineThread(7110, "active", "/src/motion/AxisController.cpp", 27, "Robin Chen", "Should the refusal also log the requested target?"))
        threads.append(lineThread(7111, "fixed", "/src/motion/AxisController.cpp", 76, "Alex Morgan", "Good catch on the backlash offset \U0001F44D"))
    write(REPO + "pullRequests/%d/threads?%s" % (pid, API), {"value": threads, "count": len(threads)})
    write(REPO + "pullRequests/%d/workitems?%s" % (pid, API),
          {"count": 1, "value": [{"id": str(pid), "url": "https://dev.azure.com/Contoso-DevOps/_apis/wit/workItems/%d" % pid}]})
    states = {2106: ["approved", "approved", "queued", "queued"], 2107: ["approved", "approved", "queued", "queued"],
              2108: ["approved"] * 4, 2110: ["approved", "queued", "approved", "approved"]}[pid]
    write(BASE + "policy/evaluations?artifactId=" + enc("vstfs:///CodeReview/CodeReviewId/%s/%d" % (PROJECT, pid)) + "&api-version=7.1-preview.1",
          policies(states))
    write(BASE + "wit/workitems?ids=%d&$expand=all&%s" % (pid, API), {"count": 1, "value": [items[pid]]})

# The board backlog and the batch of all stories.
team = "Demo%20Team"
backlog_url = "https://dev.azure.com/Contoso-DevOps/Demo/%s/_apis/work/backlogs/Microsoft.RequirementCategory/workItems?%s" % (team, API)
write(backlog_url, {"workItems": [{"target": {"id": i}} for i in list(range(2101, 2109)) + [2110]]})
old = read(BASE + "wit/workitems?ids=2101,2102,2103,2104,2105&$expand=all&" + API)
batch = {"count": 9, "value": old["value"] + [items[i] for i in (2106, 2107, 2108, 2110)]}
write(BASE + "wit/workitems?ids=2101,2102,2103,2104,2105,2106,2107,2108,2110&$expand=all&" + API, batch)

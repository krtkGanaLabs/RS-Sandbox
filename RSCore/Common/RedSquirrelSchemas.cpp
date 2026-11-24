#include "RedSquirrelSchemas.h"
#include "RedSquirrelActionLog.h"

#include "RedSquirrelAgentSchemas.h"

#include <algorithm>
#include <fstream>
#include <regex>
#include <sstream>

#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		// Each schema is one raw literal well under MSVC's 16 KB limit for a single string literal; a longer one would be
		// split into adjacent literals.

		const char* const kSettingsSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/settings.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel settings",
	"description": "UserData/settings.json and the files of Settings › Export settings. Every app setting by its key, as text. Never a key, token or password: only whether one is set.",
	"type": "object",
	"required": ["$schema", "version", "settings"],
	"properties": {
		"$schema": { "const": "rs-schema/settings.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"settings": {
			"type": "object",
			"description": "Setting key to value, one short line each (rs settings lists the keys, their choices and defaults).",
			"additionalProperties": { "type": "string", "maxLength": 200 }
		},
		"adoTokenSet": { "type": "boolean", "description": "Whether an Azure DevOps token is stored in the SecretStore. The token itself never appears." },
		"githubTokenSet": { "type": "boolean", "description": "Whether a GitHub token is stored in the SecretStore." },
		"exported": { "type": "string", "description": "Local time of an export, \"2026-11-10 21:04\"; only in exported files." }
	}
})rs";

		const char* const kSessionsSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/sessions.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel sessions",
	"description": "UserData/sessions.json. Sessions made by hand, the one active, and per repository the Code section and the tabs each session showed.",
	"type": "object",
	"required": ["$schema", "version", "manual", "active"],
	"properties": {
		"$schema": { "const": "rs-schema/sessions.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"manual": { "type": "array", "items": { "type": "string" }, "description": "Names of the sessions made by hand (their id is \"manual:<name>\")." },
		"active": { "type": "string", "description": "The active session's id: \"global\", \"pr:1174\", \"branch:story/1128\" or \"manual:<name>\"." },
		"chats": {
			"type": "object",
			"description": "Chat (conversation) id to the id of the session it was started in. Chats not listed belong to Global.",
			"additionalProperties": { "type": "string" }
		},
		"repositories": {
			"type": "object",
			"description": "By repository id.",
			"additionalProperties": {
				"type": "object",
				"properties": {
					"codeSection": {
						"type": "object",
						"description": "Session id to the Code section it showed last.",
						"additionalProperties": { "enum": ["atlas", "walkthrough", "code", "survey", "wiki"] }
					},
					"tabGroups": {
						"type": "object",
						"description": "Session id to the pages open in its tabs, as page keys (\"symbol:Name\", \"file:path\").",
						"additionalProperties": { "type": "array", "items": { "type": "string" } }
					}
				}
			}
		}
	}
})rs";

		const char* const kPromptsSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/prompts.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel prompts",
	"description": "UserData/prompts.json. The header and footer prompts each My PRs packet flow wraps around the packet, and the prompts sent or copied lately.",
	"type": "object",
	"required": ["$schema", "version", "packets"],
	"properties": {
		"$schema": { "const": "rs-schema/prompts.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"packets": {
			"type": "object",
			"description": "Flow name (\"Self-review\", \"Describe\", \"Test plan\", \"Risk check\") to its edited prompts; a flow left out uses the built-in ones.",
			"additionalProperties": {
				"type": "object",
				"properties": { "header": { "type": "string" }, "footer": { "type": "string" } }
			}
		},
		"recent": {
			"type": "array",
			"description": "Newest first, at most 20.",
			"items": {
				"type": "object",
				"required": ["kind", "text"],
				"properties": { "kind": { "type": "string" }, "text": { "type": "string" }, "when": { "type": "integer", "description": "Seconds since 1970." } }
			}
		}
	}
})rs";

		const char* const kPrChecksSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/pr-checks.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel PR checks",
	"description": "UserData/pr-checks.json. Per branch, the findings of the PR checks hidden or accepted, by finding key.",
	"type": "object",
	"required": ["$schema", "version", "branches"],
	"properties": {
		"$schema": { "const": "rs-schema/pr-checks.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"branches": {
			"type": "object",
			"additionalProperties": {
				"type": "object",
				"required": ["hidden", "accepted"],
				"properties": {
					"hidden": { "type": "array", "items": { "type": "string" } },
					"accepted": { "type": "array", "items": { "type": "string" } }
				}
			}
		}
	}
})rs";

		const char* const kPrChecklistSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/pr-checklist.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel PR review checklist",
	"description": "UserData/pr-checklist.json. Per repository and pull request (its number, else the branch with '/' as '-'), each guideline card judged in the review: open, ok or not ok, with a note.",
	"type": "object",
	"required": ["$schema", "version", "repositories"],
	"properties": {
		"$schema": { "const": "rs-schema/pr-checklist.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"repositories": {
			"type": "object",
			"additionalProperties": {
				"type": "object",
				"description": "By pull request.",
				"additionalProperties": {
					"type": "object",
					"description": "By guideline card id, \"G-NAM-03\".",
					"additionalProperties": {
						"type": "object",
						"required": ["state"],
						"properties": {
							"state": { "enum": ["open", "ok", "not-ok"] },
							"note": { "type": "string" },
							"when": { "type": "integer", "description": "Seconds since 1970 of the last change." }
						}
					}
				}
			}
		}
	}
})rs";

		const char* const kRulesSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/rules.schema.json",
	"x-rs-version": 2,
	"title": "RedSquirrel static check rules",
	"description": "<repository>/.redsquirrel/rules.json (the team's) and UserData/rules.json (yours). Lists only what it changes or adds on top of the built-in checks; a field left out keeps its value. Yours can turn off or loosen a team rule unless it is locked. A file has rules, guidelines or both.",
	"type": "object",
	"required": [],
	"anyOf": [{ "required": ["rules"] }, { "required": ["guidelines"] }],
	"properties": {
		"$schema": { "const": "rs-schema/rules.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"draft": { "type": "boolean", "description": "Written by tools/guidelines_draft.py: read it, fill in the checks, then drop this flag. RedSquirrel reads a draft like any file." },
		"guidelines": {
			"type": "array",
			"description": "Guideline cards: the guidelines as a person reads them. The packet's Guidelines card takes those of the tags a PR flow names; the review checklist lists the ones that are not checkable.",
			"items": {
				"type": "object",
				"required": ["id"],
				"properties": {
					"id": { "type": "string", "pattern": "^[A-Za-z][A-Za-z0-9]*(-[A-Za-z0-9]+)*$", "description": "Stable, \"G-NAM-03\": checklists and links point at it." },
					"title": { "type": "string" },
					"text": { "type": "string", "description": "Markdown." },
					"tags": { "type": "array", "items": { "type": "string", "pattern": "^[a-z0-9][a-z0-9-]*$" }, "description": "\"naming\", \"threading\", \"ui\", \"process\", ..." },
					"source": { "$ref": "#/$defs/source" },
					"checkable": { "type": "boolean", "description": "false (the default): only a person can judge it; true: the rules in checks do." },
					"checks": { "type": "array", "items": { "type": "string" }, "description": "Ids of the rules that check this card; empty until a person writes them." }
				}
			}
		},
		"rules": {
			"type": "array",
			"items": {
				"type": "object",
				"required": ["id"],
				"properties": {
					"id": { "type": "string", "description": "A built-in check id (long-function, empty-catch ...) to change it, or a new id for the team's own rule." },
					"title": { "type": "string" },
					"level": { "type": "integer", "minimum": 0, "maximum": 3, "description": "0 Essentials, 1 Team, 2 Style, 3 Everything: the rule runs at this level and above." },
					"severity": { "enum": ["error", "warning", "note"] },
					"enabled": { "type": "boolean" },
					"locked": { "type": "boolean", "description": "Team file only: your file can then only make the rule stricter." },
					"kind": { "enum": ["static", "pattern", "naming", "include", "banned-api", "file-header", "pr"] },
					"check": { "type": "string", "description": "static: the built-in check id when it differs from the rule id. pr: commit-subject, subject-length, work-item, pr-description, tests-touched, branch-name, target-branch, work-item-title or diff-content (the rule id when left out)." },
					"options": {
						"type": "object",
						"properties": { "limit": { "type": "integer", "minimum": 1, "description": "long-function and large-file: lines; complexity: decision points; deep-nesting: blocks; many-parameters: parameters; test-many-assertions: assertions in one test; file-header: the first lines it looks at (10); pr subject-length: characters (72); pr pr-description: the fewest characters (1)." } }
					},
					"pattern": { "type": "string", "maxLength": 300, "description": "At most 300 characters and no repeated group with a repeat inside, like (x+)+. pattern: a regular expression (ECMAScript) tried on each line. naming: the whole name must match it. file-header: searched in the first lines. pr commit-subject, branch-name, work-item: searched in the subject, the branch name, the commit texts." },
					"files": { "type": "string", "description": "pattern, include, banned-api, file-header: a glob, \"**/*.cpp\"." },
					"forbidden": { "type": "array", "items": { "type": "string" }, "description": "include: regular expressions an include as written (<vector>, \"Foo.h\") must not match. pr diff-content: what an added line must not match." },
					"required": { "type": "array", "items": { "type": "string" }, "description": "include: each must match one include of the file outside #if." },
					"order": { "type": "array", "items": { "type": "string" }, "description": "include: groups in order; an include's group is the first that matches, an include in no group is free; each #if, #elif and #else branch is ordered on its own." },
					"names": { "type": "array", "items": { "type": "string" }, "description": "banned-api: names, \"strcpy\" (also std::strcpy) or \"std::auto_ptr\". pr diff-content: words an added line must not have, in any case." },
					"members": { "type": "boolean", "description": "banned-api: a plain name is also found as a member, obj.free() and ptr->free() (false)." },
					"sources": { "type": "array", "items": { "type": "string" }, "description": "pr tests-touched: globs of the source files." },
					"tests": { "type": "array", "items": { "type": "string" }, "description": "pr tests-touched: globs of the test files." },
					"match": { "enum": ["call", "identifier"], "description": "banned-api: only calls (the default) or every use of the name." },
					"replacement": { "type": "string", "description": "banned-api: what to use instead, added to the finding." },
					"symbol": { "enum": ["function", "class", "struct", "enum", "member", "namespace"], "description": "naming: which names." },
					"message": { "type": "string" },
					"source": { "$ref": "#/$defs/source" }
				}
			}
		}
	},
	"$defs": {
		"source": {
			"description": "The team document the rule enforces; findings and reports cite it as \"<doc> §<section>\". A plain string is taken as the doc.",
			"type": ["object", "string"],
			"required": ["doc"],
			"properties": {
				"doc": { "type": "string", "description": "The document's name, \"Style guide\"." },
				"section": { "type": "string", "description": "The section, \"3.2\"." },
				"url": { "type": "string", "description": "A link to the page or heading; SARIF reports give it as helpUri." }
			}
		}
	}
})rs";

		const char* const kBaselineSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/baseline.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel static check baseline",
	"description": "Reports/<repository>/baseline/<branch>.json. A whole-repository static run kept to compare later runs with: what is new, fixed or unchanged. Findings are matched by key, which ignores the line number.",
	"type": "object",
	"required": ["$schema", "version", "repository", "branch", "checks", "findings"],
	"properties": {
		"$schema": { "const": "rs-schema/baseline.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"repository": { "type": "string" },
		"branch": { "type": "string" },
		"commit": { "type": "string" },
		"created": { "type": "string", "description": "Local time, \"2026-11-11 09:30\"." },
		"checks": { "type": "array", "items": { "type": "string" }, "description": "The check ids that ran." },
		"findings": {
			"type": "array",
			"items": {
				"type": "object",
				"required": ["key", "check", "path"],
				"properties": {
					"key": { "type": "string", "description": "check|path|symbol|hash of the line's text without extra white space (#2 for an identical repeat)." },
					"check": { "type": "string" },
					"path": { "type": "string" },
					"line": { "type": "integer" },
					"symbol": { "type": "string" },
					"message": { "type": "string" }
				}
			}
		}
	}
})rs";

		const char* const kWalkthroughSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/walkthrough.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel walkthrough",
	"description": "UserData/walkthrough.json. Per repository id, the parts of the Code place's Walkthrough marked read and the step shown.",
	"type": "object",
	"required": ["$schema", "version", "repositories"],
	"properties": {
		"$schema": { "const": "rs-schema/walkthrough.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"repositories": {
			"type": "object",
			"additionalProperties": {
				"type": "object",
				"required": ["done", "at"],
				"properties": {
					"done": { "type": "array", "items": { "type": "string" } },
					"at": { "type": "integer", "minimum": 0 }
				}
			}
		}
	}
})rs";

		const char* const kWikiSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/wiki.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel wiki",
	"description": "UserData/wiki.json. Per repository id, the Wiki page shown and the folders closed in its list. The wiki folder and the guidelines page are settings (wiki_folder, wiki_guidelines).",
	"type": "object",
	"required": ["$schema", "version", "repositories"],
	"properties": {
		"$schema": { "const": "rs-schema/wiki.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"repositories": {
			"type": "object",
			"additionalProperties": {
				"type": "object",
				"properties": {
					"shown": { "type": "string", "description": "The page, relative to the wiki folder, with '/'." },
					"closedFolders": { "type": "array", "items": { "type": "string" } }
				}
			}
		}
	}
})rs";

		const char* const kGuideMeSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/guideme.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel Guide me progress",
	"description": "UserData/guideme.json. Per repository id and route id, the steps done or skipped with a one-line note each. The routes themselves are files in data/guideme/routes (data/guideme/routes.schema.json). Progress made on an older version of a route starts again.",
	"type": "object",
	"required": ["$schema", "version", "repositories"],
	"properties": {
		"$schema": { "const": "rs-schema/guideme.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"repositories": {
			"type": "object",
			"additionalProperties": {
				"type": "object",
				"properties": {
					"routes": {
						"type": "object",
						"additionalProperties": {
							"type": "object",
							"properties": {
								"version": { "type": "integer", "minimum": 1, "description": "The route's version when this progress was made." },
								"started": { "type": "string" },
								"lastUsed": { "type": "string" },
								"finished": { "type": "string", "description": "Empty until the last step is done or skipped." },
								"steps": {
									"type": "object",
									"additionalProperties": {
										"type": "object",
										"properties": {
											"state": { "enum": ["open", "done", "skipped"] },
											"note": { "type": "string" }
										}
									}
								}
							}
						}
					}
				}
			}
		}
	}
})rs";

		const char* const kTestSuiteSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/test-suite.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel integration test suites",
	"description": "UserData/test-suites.json: per repository folder, the suites as edited in Tests › Integration. A suite file in <repository>/.redsquirrel/tests (and what test_import accepts) is format rs-testsuite/1: $defs/suiteFile, with steps made of {\"do\": ...} objects ($defs/step). $defs/suite is the editor's stored shape of the same suite.",
	"type": "object",
	"required": ["$schema", "version", "repositories"],
	"properties": {
		"$schema": { "const": "rs-schema/test-suite.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"repositories": {
			"type": "object",
			"description": "By repository folder (UTF-8, '/').",
			"additionalProperties": {
				"type": "object",
				"required": ["suites"],
				"properties": { "suites": { "type": "array", "items": { "$ref": "#/$defs/suite" } } }
			}
		}
	},
	"$defs": {
		"suiteFile": {
			"type": "object",
			"description": "A suite file, format rs-testsuite/1: what test_import saves as a draft and TestBench runs after a person approves it. Unknown fields are ignored.",
			"required": ["format", "name", "tests"],
			"properties": {
				"format": { "const": "rs-testsuite/1" },
				"name": { "type": "string", "minLength": 1 },
				"session": { "type": "string", "description": "The group it is shown under; default \"Default\"." },
				"description": { "type": "string" },
				"tags": { "type": "array", "items": { "type": "string" } },
				"environments": { "type": "array", "items": { "enum": ["simulation", "testbench"] }, "description": "Where its APACE steps may run; default [\"simulation\"]." },
				"variables": { "type": "object", "additionalProperties": { "type": "string" }, "description": "Used as ${name} in step texts." },
				"setup": { "type": "array", "items": { "$ref": "#/$defs/step" } },
				"tests": { "type": "array", "minItems": 1, "items": { "$ref": "#/$defs/fileTest" } },
				"teardown": { "type": "array", "items": { "$ref": "#/$defs/step" }, "description": "Always runs." },
				"onFailure": { "type": "array", "items": { "$ref": "#/$defs/step" }, "description": "Evidence collected when a test fails." }
			}
		},
		"fileTest": {
			"type": "object",
			"required": ["name", "steps"],
			"properties": {
				"name": { "type": "string", "minLength": 1, "description": "Unique within the suite." },
				"tags": { "type": "array", "items": { "type": "string" } },
				"retries": { "type": "integer", "minimum": 0 },
				"timeout": { "type": "number", "description": "Seconds; default 1800." },
				"steps": { "type": "array", "minItems": 1, "items": { "$ref": "#/$defs/step" } },
				"onFailure": { "type": "array", "items": { "$ref": "#/$defs/step" } },
				"matrix": { "type": "array", "items": { "type": "object" }, "description": "One test per row; the row's values are variables." }
			}
		},
		"step": {
			"type": "object",
			"required": ["do"],
			"properties": {
				"do": { "enum": ["run", "script", "expect_file", "wait", "wait_for", "log_mark", "expect_log", "screenshot", "set", "note",
					"apace", "apace_expect", "apace_wait", "app", "app_start", "app_stop", "apace_process"] },
				"title": { "type": "string" },
				"args": { "type": "array", "items": { "type": "string" }, "description": "run: the program first, then its arguments (no shell)." },
				"path": { "type": "string", "description": "script: a .ps1, app: a .rsui, both inside the repository (no absolute path, no \"..\"); expect_file, wait_for, log_mark: a file." },
				"line": { "type": "string", "description": "apace, apace_expect, apace_wait: one remote-control line." },
				"text": { "type": "string", "description": "note: the text; set: the value." },
				"value": { "type": "string", "description": "set: the value (\"text\" works too)." },
				"name": { "type": "string", "description": "set: the variable; log_mark, expect_log: the mark's name." },
				"mark": { "type": "string" },
				"program": { "type": "string", "description": "app_start, app_stop: a program named in bench.json." },
				"process": { "type": "string", "description": "apace_process: an existing APACE process." },
				"cwd": { "type": "string" },
				"expect": { "type": "string", "description": "A regular expression the output, reply or file must match." },
				"reject": { "type": "string", "description": "A regular expression that must not match." },
				"exitCode": { "type": ["integer", "null"], "description": "Default 0; null accepts any." },
				"saveAs": { "type": "string", "description": "A variable that receives the output." },
				"seconds": { "type": "number" },
				"timeout": { "type": "number", "description": "Seconds; default 300." },
				"maxSeconds": { "type": "number" },
				"poll": { "type": "number" },
				"soft": { "type": "boolean", "description": "A soft check: recorded, the test goes on." },
				"newerThanRun": { "type": "boolean" }
			}
		},
		"suite": {
			"type": "object",
			"required": ["name", "tests"],
			"properties": {
				"name": { "type": "string" },
				"source": { "type": "string", "description": "The suite file's name, or \"sample\" for the built-in stub suites." },
				"tests": { "type": "array", "items": { "$ref": "#/$defs/test" } },
				"dataTable": {
					"type": "object",
					"description": "One run per row.",
					"properties": {
						"columns": { "type": "array", "items": { "type": "string" } },
						"rows": { "type": "array", "items": { "type": "array", "items": { "type": "string" } } }
					}
				}
			}
		},
		"test": {
			"type": "object",
			"required": ["name"],
			"properties": {
				"name": { "type": "string" },
				"tags": { "type": "array", "items": { "type": "string" } },
				"nodes": { "type": "array", "items": { "$ref": "#/$defs/node" }, "description": "The editor's flow of nodes; a file suite has \"steps\" ($defs/fileTest) instead." },
				"verbs": { "type": "array", "items": { "type": "string" }, "description": "The hook verbs it calls." },
				"handlers": { "type": "array", "items": { "type": "string" } },
				"files": { "type": "array", "items": { "type": "string" } },
				"failsInSample": { "type": "boolean" }
			}
		},
		"node": {
			"type": "object",
			"required": ["kind", "text"],
			"properties": {
				"kind": { "enum": ["Setup", "Call", "WaitEvent", "And", "Assert", "Teardown"] },
				"text": { "type": "string" },
				"axis": { "type": "string", "description": "The axis a Call moves." },
				"underAnd": { "type": "boolean", "description": "An Assert right after an And belongs to it." },
				"properties": { "type": "object", "additionalProperties": { "type": "string" } },
				"steps": {
					"type": "array",
					"description": "A keyword Call's ordered steps.",
					"items": { "type": "object", "required": ["action"], "properties": { "action": { "type": "string" }, "value": { "type": "string" } } }
				}
			}
		}
	}
})rs";

		const char* const kStaticReportSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/static-report.schema.json",
	"x-rs-version": 3,
	"title": "RedSquirrel static check report",
	"description": "One run of the static checks: Reports/<repository>/static-*.json, Tests › Static › Export JSON, rs static --format json. Opened again under Tests › Reports.",
	"type": "object",
	"required": ["kind", "scope", "findings"],
	"properties": {
		"$schema": { "const": "rs-schema/static-report.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"kind": { "const": "static" },
		"scope": { "type": "string", "description": "\"Repository x\", \"Branch b · changed files\", \"Path src/planner\"." },
		"root": { "type": "string" },
		"started": { "type": "string", "description": "Local time, \"2026-11-10 21:04\"." },
		"seconds": { "type": "number" },
		"files": { "type": "integer" },
		"lines": { "type": "integer" },
		"cancelled": { "type": "boolean" },
		"checks": { "type": "array", "items": { "type": "string" }, "description": "The check ids that ran." },
		"findings": {
			"type": "array",
			"items": {
				"type": "object",
				"required": ["check", "path", "line", "message"],
				"properties": {
					"check": { "type": "string" },
					"path": { "type": "string", "description": "Relative to root, with '/'." },
					"line": { "type": "integer", "minimum": 0 },
					"end": { "type": "integer", "minimum": 0 },
					"symbol": { "type": "string" },
					"message": { "type": "string" },
					"severity": { "enum": ["error", "warning", "note"], "description": "Only when the rules used changed it from the check's own." },
					"source": { "$ref": "#/$defs/source", "description": "Only when the rule names a source: the team document it enforces." }
				}
			}
		},
		"checkInfo": {
			"type": "array",
			"description": "Only when rules were used: how each check that ran was named and rated.",
			"items": {
				"type": "object",
				"required": ["id", "severity"],
				"properties": {
					"id": { "type": "string" }, "name": { "type": "string" }, "category": { "type": "string" }, "level": { "type": "integer" },
					"severity": { "enum": ["error", "warning", "note"] }, "why": { "type": "string" },
					"source": { "$ref": "#/$defs/source" }
				}
			}
		}
	},
	"$defs": {
		"source": {
			"type": "object",
			"required": ["doc"],
			"properties": { "doc": { "type": "string" }, "section": { "type": "string" }, "url": { "type": "string" } }
		}
	}
})rs";

		const char* const kPacketSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/packet.schema.json",
	"x-rs-version": 3,
	"title": "RedSquirrel My PRs packet",
	"description": "A branch's packet as data (PR › My PRs › Export packet): the flow's header prompt, the sections as Markdown and the footer prompt. Reports/<repository>/packet-*.json.",
	"type": "object",
	"required": ["$schema", "version", "kind", "branch", "flow", "header", "sections", "footer"],
	"properties": {
		"$schema": { "const": "rs-schema/packet.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"kind": { "const": "packet" },
		"branch": { "type": "string" },
		"base": { "type": "string" },
		"flow": { "type": "string", "description": "\"Review\", \"Self-review\", \"Describe\", \"Test plan\", \"Risk check\" or a flow of .redsquirrel/flows/pr." },
		"depth": { "enum": ["small", "full"], "description": "Depth of the Gather Context card." },
		"guidelineTags": { "type": "array", "items": { "type": "string" }, "description": "The tags whose guideline cards the Guidelines card took (the flow's, or the ones asked for); left out when none were named." },
		"guidelines": { "type": "array", "items": { "type": "string" }, "description": "The ids of the guideline cards in the Guidelines card; left out when there were none." },
		"tokens": { "type": "integer", "description": "About how many tokens the packet has." },
		"contents": { "type": "array", "description": "Gather Context: every included item with id, group, title, path and line." },
		"notIncluded": { "type": "array", "description": "Gather Context: what the token budget cut, so no one has to search for it." },
		"nameOnly": { "type": "array", "description": "Gather Context: plain text matches of changed function names in files the index did not link." },
		"made": { "type": "string", "description": "Local time." },
		"header": { "type": "string" },
		"sections": {
			"type": "array",
			"items": {
				"type": "object",
				"required": ["title", "markdown"],
				"properties": { "title": { "type": "string" }, "markdown": { "type": "string" } }
			}
		},
		"footer": { "type": "string" }
	}
})rs";

		const char* const kReportIndexSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/report-index.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel report index",
	"description": "Reports/<repository>/index.json: every report in the folder, newest first, rewritten whenever one is made, exported or imported.",
	"type": "object",
	"required": ["$schema", "version", "repository", "reports"],
	"properties": {
		"$schema": { "const": "rs-schema/report-index.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"repository": { "type": "string" },
		"reports": {
			"type": "array",
			"items": {
				"type": "object",
				"required": ["file", "kind"],
				"properties": {
					"file": { "type": "string", "description": "The file name in the folder." },
					"kind": { "enum": ["static", "packet", "export"] },
					"title": { "type": "string" },
					"made": { "type": "string" },
					"findings": { "type": "integer" },
					"imported": { "type": "boolean" },
					"schema": { "type": "string", "description": "The $schema the file names, when it is JSON." }
				}
			}
		}
	}
})rs";

		const char* const kFlowPresetsSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/flow-presets.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel flow presets index",
	"description": "presets/index.json (shipped) and <repository>/.redsquirrel/flows/presets/index.json (the team's). The ready-made flows by section, each a flow file next to the index. Made from the flow files by rs flows index.",
	"type": "object",
	"required": ["$schema", "version", "presets"],
	"properties": {
		"$schema": { "const": "rs-schema/flow-presets.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"presets": {
			"type": "array",
			"items": {
				"type": "object",
				"required": ["id", "name", "section", "file"],
				"properties": {
					"id": { "type": "string", "description": "The file's stem; a team preset with the same id replaces a shipped one." },
					"name": { "type": "string" },
					"section": { "type": "string", "description": "PR, Ask and Atlas, Tests, Code analysis, Process, or a team's own." },
					"purpose": { "type": "string", "description": "One line." },
					"tags": { "type": "array", "items": { "type": "string" } },
					"stage": { "type": "string", "description": "beta while testers try it." },
					"file": { "type": "string", "description": "The flow file, relative to the index, with '/'." },
					"dsl": { "type": "string", "description": "The flow as one line (a>b|c), empty when it has no one-line form." },
					"needsModel": { "type": "boolean", "description": "A step asks a model; offline the flow runs as a dry run." }
				}
			}
		}
	}
}
)rs";

		const char* const kFlowFeedbackSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/flow-feedback.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel flow preset feedback",
	"description": "UserData/flow-feedback.json. What a tester thought of each preset: a rating and a note, written atomically (the previous copy kept as .bak).",
	"type": "object",
	"required": ["$schema", "version", "presets"],
	"properties": {
		"$schema": { "const": "rs-schema/flow-feedback.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"presets": {
			"type": "object",
			"description": "By preset id.",
			"additionalProperties": {
				"type": "object",
				"required": ["rating", "note"],
				"properties": {
					"rating": { "type": "integer", "minimum": 0, "maximum": 5, "description": "1 to 5; 0 when only a note was left." },
					"note": { "type": "string", "maxLength": 4000 },
					"updated": { "type": "string", "description": "UTC, ISO 8601." }
				}
			}
		}
	}
}
)rs";

		const char* const kFlowXsd = R"rs(<?xml version="1.0" encoding="UTF-8"?>
<!-- RedSquirrel flow files (rs-schema/flow.xsd): Flows/*.xml and <repository>/.redsquirrel/flows/*.xml.
     Written by FlowToXml and read by FlowFromXml. Two roots: <RedSquirrelFlow schema="2"> is the flow file (what the editor
     saves); <APACE FileType="RedSquirrelFlow"> is the older file, still read and never written. Unknown node types and
     settings are skipped with a warning on load. -->
<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema" elementFormDefault="qualified" version="3">
	<!-- The flow file (schema 2). -->
	<xs:element name="RedSquirrelFlow">
		<xs:complexType>
			<xs:sequence>
				<xs:element name="name" type="xs:string"/>
				<xs:element name="description" type="xs:string"/>
				<!-- The list the flow is shown under; left out when empty. -->
				<xs:element name="section" type="xs:string" minOccurs="0"/>
				<!-- "beta" for a preset still being tried out; left out for a finished flow. -->
				<xs:element name="stage" type="xs:string" minOccurs="0"/>
				<!-- Run flow: at most this many steps when the flow runs nested inside another; left out for no cap. -->
				<xs:element name="stepCap" type="xs:int" minOccurs="0"/>
				<!-- Words to find the flow by in the library: pr, offline, small, ... -->
				<xs:element name="tags" minOccurs="0">
					<xs:complexType>
						<xs:sequence>
							<xs:element name="tag" type="xs:string" minOccurs="0" maxOccurs="unbounded"/>
						</xs:sequence>
					</xs:complexType>
				</xs:element>
				<xs:element name="nodes">
					<xs:complexType>
						<xs:sequence>
							<xs:element name="node" type="Node2Type" minOccurs="0" maxOccurs="unbounded"/>
						</xs:sequence>
					</xs:complexType>
				</xs:element>
				<!-- Data wires: one node's output port into another node's input port, typed by the node specs. -->
				<xs:element name="wires">
					<xs:complexType>
						<xs:sequence>
							<xs:element name="wire" minOccurs="0" maxOccurs="unbounded">
								<xs:complexType>
									<xs:attribute name="from" type="xs:unsignedInt" use="required"/>
									<xs:attribute name="fromPort" type="xs:string" use="required"/>
									<xs:attribute name="to" type="xs:unsignedInt" use="required"/>
									<xs:attribute name="toPort" type="xs:string" use="required"/>
								</xs:complexType>
							</xs:element>
						</xs:sequence>
					</xs:complexType>
				</xs:element>
				<!-- Where the editor drew things; a node without an entry stays at 0,0. -->
				<xs:element name="layout">
					<xs:complexType>
						<xs:sequence>
							<xs:element name="node" minOccurs="0" maxOccurs="unbounded">
								<xs:complexType>
									<xs:attribute name="id" type="xs:unsignedInt" use="required"/>
									<xs:attribute name="x" type="xs:decimal" use="required"/>
									<xs:attribute name="y" type="xs:decimal" use="required"/>
								</xs:complexType>
							</xs:element>
							<!-- A titled rectangle behind some nodes. -->
							<xs:element name="frame" minOccurs="0" maxOccurs="unbounded">
								<xs:complexType>
									<xs:sequence>
										<xs:element name="node" minOccurs="0" maxOccurs="unbounded">
											<xs:complexType>
												<xs:attribute name="id" type="xs:unsignedInt" use="required"/>
											</xs:complexType>
										</xs:element>
									</xs:sequence>
									<xs:attribute name="title" type="xs:string" use="required"/>
								</xs:complexType>
							</xs:element>
						</xs:sequence>
					</xs:complexType>
				</xs:element>
			</xs:sequence>
			<xs:attribute name="schema" type="xs:unsignedInt" use="required" fixed="2"/>
		</xs:complexType>
	</xs:element>

	<xs:complexType name="Node2Type">
		<xs:sequence>
			<xs:element name="name" type="xs:string"/>
			<xs:element name="maxVisits" type="xs:unsignedInt"/>
			<!-- The one-line step the node was made from, "ts.query:perf"; left out for a node drawn by hand. -->
			<xs:element name="dsl" type="xs:string" minOccurs="0"/>
			<xs:element name="settings">
				<xs:complexType>
					<xs:sequence>
						<xs:element name="setting" minOccurs="0" maxOccurs="unbounded">
							<xs:complexType>
								<xs:simpleContent>
									<xs:extension base="xs:string">
										<xs:attribute name="key" type="xs:string" use="required"/>
									</xs:extension>
								</xs:simpleContent>
							</xs:complexType>
						</xs:element>
					</xs:sequence>
				</xs:complexType>
			</xs:element>
			<!-- Control links from this node: output pin, input pin of the target, target node id (pins 1 to 127, out=127 is the on-error link). -->
			<xs:element name="links">
				<xs:complexType>
					<xs:sequence>
						<xs:element name="link" minOccurs="0" maxOccurs="unbounded">
							<xs:complexType>
								<xs:attribute name="out" type="xs:unsignedInt" use="required"/>
								<xs:attribute name="in" type="xs:unsignedInt" use="required"/>
								<xs:attribute name="to" type="xs:unsignedInt" use="required"/>
							</xs:complexType>
						</xs:element>
					</xs:sequence>
				</xs:complexType>
			</xs:element>
		</xs:sequence>
		<!-- The registered node type, "NodeAgent", "NodeApproval", "NodeSubflow", ... -->
		<xs:attribute name="type" type="xs:string" use="required"/>
		<!-- Unique in the flow; the start and end nodes have fixed ids. -->
		<xs:attribute name="id" type="xs:unsignedInt" use="required"/>
		<!-- The node spec's version the node was saved with. -->
		<xs:attribute name="version" type="xs:unsignedInt" use="optional"/>
	</xs:complexType>

	<!-- Older files (still read, never written): the schema-1 flow. -->
	<xs:element name="APACE">
		<xs:complexType>
			<xs:sequence>
				<xs:element name="flow" type="FlowType"/>
			</xs:sequence>
			<xs:attribute name="FileType" type="xs:string" use="required" fixed="RedSquirrelFlow"/>
			<xs:attribute name="Version" type="xs:string" use="optional" default="1.0"/>
		</xs:complexType>
	</xs:element>

	<xs:complexType name="FlowType">
		<xs:sequence>
			<xs:element name="name" type="xs:string"/>
			<xs:element name="description" type="xs:string" minOccurs="0"/>
			<!-- The list the flow is shown under; left out when empty. -->
			<xs:element name="section" type="xs:string" minOccurs="0"/>
			<!-- "beta" for a preset still being tried out; left out for a finished flow. -->
			<xs:element name="stage" type="xs:string" minOccurs="0"/>
			<xs:element name="stepCap" type="xs:int" minOccurs="0"/>
			<!-- Words to find the flow by in the library: pr, offline, small, ... -->
			<xs:element name="tags" minOccurs="0">
				<xs:complexType>
					<xs:sequence>
						<xs:element name="item" type="xs:string" minOccurs="0" maxOccurs="unbounded"/>
					</xs:sequence>
				</xs:complexType>
			</xs:element>
			<xs:element name="nodes" minOccurs="0">
				<xs:complexType>
					<xs:sequence>
						<xs:element name="item" type="NodeType" minOccurs="0" maxOccurs="unbounded"/>
					</xs:sequence>
				</xs:complexType>
			</xs:element>
		</xs:sequence>
	</xs:complexType>

	<xs:complexType name="NodeType">
		<xs:sequence>
			<!-- The registered node type, "NodeAgent", "NodeApproval", "NodeSubflow", ... -->
			<xs:element name="nodeType" type="xs:string"/>
			<!-- Unique in the flow; the start and end nodes have fixed ids. -->
			<xs:element name="id" type="xs:unsignedInt"/>
			<xs:element name="name" type="xs:string"/>
			<xs:element name="maxVisits" type="xs:unsignedInt" minOccurs="0"/>
			<!-- The one-line step the node was made from, "ts.query:perf"; left out for a node drawn by hand. -->
			<xs:element name="dsl" type="xs:string" minOccurs="0"/>
			<xs:element name="connections" minOccurs="0">
				<xs:complexType>
					<xs:sequence>
						<!-- One link from this node: "out=1|in=1|node=5" (output pin, input pin of the target, target node id; pins 1 to 127, out=127 is the on-error link). -->
						<xs:element name="item" type="ConnectionType" minOccurs="0" maxOccurs="unbounded"/>
					</xs:sequence>
				</xs:complexType>
			</xs:element>
			<!-- The canvas position, "X=10.0|Y=20.0". -->
			<xs:element name="nodePosition" type="PositionType" minOccurs="0"/>
			<xs:element name="properties" minOccurs="0">
				<xs:complexType>
					<xs:sequence>
						<!-- One element per setting of the node type, named by the setting's key, its value as text. -->
						<xs:any minOccurs="0" maxOccurs="unbounded" processContents="skip"/>
					</xs:sequence>
				</xs:complexType>
			</xs:element>
		</xs:sequence>
	</xs:complexType>

	<xs:simpleType name="ConnectionType">
		<xs:restriction base="xs:string">
			<xs:pattern value="out=[0-9]+\|in=[0-9]+\|node=[0-9]+"/>
		</xs:restriction>
	</xs:simpleType>

	<xs:simpleType name="PositionType">
		<xs:restriction base="xs:string">
			<xs:pattern value="X=-?[0-9]+(\.[0-9]+)?\|Y=-?[0-9]+(\.[0-9]+)?"/>
		</xs:restriction>
	</xs:simpleType>
</xs:schema>
)rs";

		const char* const kReplaySchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/replay.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel branch replay setup",
	"description": "<repository>/.redsquirrel/replay.json (the team's) or one entry of UserData/replay.json under repositories.<folder> or repositories.default (yours). How Update branch replays a branch onto the latest main branch. Every field is optional; a field left out keeps its default.",
	"type": "object",
	"required": [],
	"properties": {
		"$schema": { "const": "rs-schema/replay.schema.json" },
		"version": { "type": "integer", "minimum": 1 },
		"remote": { "type": "string", "default": "origin" },
		"mainBranch": { "type": "string", "default": "master" },
		"backupPattern": { "type": "string", "default": "backup/<branch>-<date>", "description": "<branch> is the branch, <date> today as YYYY-MM-DD." },
		"newBranchPattern": { "type": "string", "default": "<branch>-replay" },
		"conflictRules": {
			"type": "array",
			"description": "The first rule whose glob matches a conflicted file proposes its side; the person still confirms.",
			"items": {
				"type": "object",
				"required": ["glob", "take"],
				"properties": {
					"glob": { "type": "string", "description": "* within a folder, ** over folders, ? one character; without a '/' it matches the file name anywhere." },
					"take": { "enum": ["master", "mine"] }
				}
			}
		},
		"build": { "type": "array", "items": { "type": "string" }, "description": "The program, then each argument; never a shell line." },
		"test": { "type": "array", "items": { "type": "string" }, "description": "The program, then each argument; never a shell line." },
		"checklist": { "type": "array", "items": { "type": "string" }, "description": "What to look at before pushing." },
		"repositories": { "type": "object", "description": "UserData/replay.json only: a setup per repository folder ('/'), or default.", "additionalProperties": { "type": "object" } }
	}
})rs";

		const char* const kTestSetSchema = R"rs({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "rs-schema/test-set.schema.json",
	"x-rs-version": 1,
	"title": "RedSquirrel integration test set",
	"description": "One test set as the engine reads and writes it (format rs-testset/1): a Setup and a Teardown plan, tests with a precondition, inputs, expectations and a budget, and a data table whose rows run each data-driven test once. Every number is text, so a cell can stand in for it: \"row.<column>\" is the cell of that column in the row being run. A test set saved by the editor before this format (UserData/test-suites.json, a suite with tests made of nodes) is not this shape; it is read, not validated, and written back in this one.",
	"type": "object",
	"required": ["$schema", "format", "name", "tests"],
	"additionalProperties": false,
	"properties": {
		"$schema": { "const": "rs-schema/test-set.schema.json" },
		"format": { "const": "rs-testset/1" },
		"name": { "type": "string", "minLength": 1 },
		"setup": { "type": "array", "items": { "$ref": "#/$defs/planStep" }, "description": "Runs before every test and row; the default plan when missing." },
		"teardown": { "type": "array", "items": { "$ref": "#/$defs/planStep" }, "description": "Runs after every test and row, whatever happened; the default plan when missing." },
		"shuffle": { "type": "boolean", "description": "Run the tests and rows in a random order that depends only on shuffleSeed." },
		"shuffleSeed": { "type": "integer", "minimum": 0 },
		"tests": { "type": "array", "items": { "$ref": "#/$defs/test" } },
		"dataTable": { "$ref": "#/$defs/dataTable" }
	},
	"$defs": {
		"planStep": {
			"type": "object",
			"required": ["step"],
			"additionalProperties": false,
			"properties": {
				"step": { "enum": ["remember-state", "sim-on", "reset-all", "home-axes", "restore-params", "restore-sim-and-selection", "dirty-check"] },
				"axes": { "type": "array", "items": { "type": "string" }, "description": "home-axes: the axes to home." }
			}
		},
		"test": {
			"type": "object",
			"required": ["name", "target", "expectations"],
			"additionalProperties": false,
			"properties": {
				"name": { "type": "string", "minLength": 1 },
				"tags": { "type": "array", "items": { "type": "string" } },
				"targetKind": { "enum": ["process", "playbook"], "description": "Default process. A playbook may be named only when it is Verified." },
				"target": { "type": "string", "description": "The APACE process, or the playbook's name." },
				"precondition": { "$ref": "#/$defs/precondition" },
				"inputs": { "type": "array", "items": { "$ref": "#/$defs/input" } },
				"expectations": { "type": "array", "items": { "$ref": "#/$defs/expectation" }, "description": "Empty means: the process ends Done." },
				"budgetMs": { "type": "integer", "minimum": 1, "description": "The most the run may take; missing: the baseline plus 20 %." },
				"baselineMs": { "type": "integer", "minimum": 1 },
				"perRow": { "type": "boolean", "description": "Default true: once per data table row." }
			}
		},
		"precondition": {
			"type": "object",
			"additionalProperties": false,
			"properties": {
				"simulationOn": { "type": "boolean" },
				"homedAxes": { "type": "array", "items": { "type": "string" } },
				"config": { "type": "string" },
				"user": { "type": "string" }
			}
		},
		"input": {
			"type": "object",
			"required": ["module", "name", "value"],
			"additionalProperties": false,
			"properties": {
				"module": { "type": "string" },
				"name": { "type": "string" },
				"value": { "type": "string", "description": "A value, or row.<column>." }
			}
		},
		"expectation": {
			"type": "object",
			"required": ["kind"],
			"additionalProperties": false,
			"properties": {
				"kind": { "enum": ["end-state", "axis-position", "data-value", "log-clean", "node-path", "timing"] },
				"label": { "type": "string" },
				"subject": { "type": "string", "description": "axis-position: the axis; data-value: object.field; node-path: the node path; timing: a step, empty for the whole run." },
				"atStep": { "type": "string", "description": "axis-position: a named step; empty for the end of the run." },
				"op": { "enum": ["==", "!=", "<", "<=", ">", ">=", "contains", "range", "exists"], "description": "data-value only; default ==." },
				"expected": { "type": "string", "description": "end-state: Done or Error; the value for the others." },
				"tolerance": { "type": "string", "description": "Inclusive: exactly the tolerance away still passes." },
				"minimum": { "type": "string" },
				"maximum": { "type": "string", "description": "timing: the limit in ms; empty: the test's budget." },
				"noWarnings": { "type": "boolean", "description": "log-clean: WARN lines fail too." },
				"allow": { "type": "array", "items": { "type": "string" }, "description": "log-clean: lines containing one of these texts are known and ignored." },
				"reached": { "type": "boolean", "description": "node-path: false when the node must not be reached." }
			}
		},
		"dataTable": {
			"type": "object",
			"required": ["columns", "rows"],
			"additionalProperties": false,
			"properties": {
				"columns": { "type": "array", "items": { "$ref": "#/$defs/column" } },
				"rows": { "type": "array", "items": { "type": "array", "items": { "type": "string" } }, "description": "One text per column." },
				"rowLabels": { "type": "array", "items": { "type": "string" } }
			}
		},
		"column": {
			"type": "object",
			"required": ["name"],
			"additionalProperties": false,
			"properties": {
				"name": { "type": "string", "minLength": 1 },
				"role": { "enum": ["input", "expected", "tolerance", "note"] },
				"unit": { "type": "string" },
				"binds": { "type": "string", "description": "Input: Module/Name of the parameter it writes; Expected and Tolerance: the label of the expectation it feeds." }
			}
		}
	}
})rs";

		struct Embedded { const char* kind; const char* text; };
		const Embedded kEmbedded[] = {
			{ "settings", kSettingsSchema }, { "sessions", kSessionsSchema }, { "prompts", kPromptsSchema }, { "pr-checks", kPrChecksSchema },
			{ "walkthrough", kWalkthroughSchema }, { "wiki", kWikiSchema }, { "guideme", kGuideMeSchema }, { "test-suite", kTestSuiteSchema }, { "static-report", kStaticReportSchema },
			{ "packet", kPacketSchema }, { "report-index", kReportIndexSchema }, { "rules", kRulesSchema }, { "pr-checklist", kPrChecklistSchema }, { "baseline", kBaselineSchema }, { "replay", kReplaySchema }, { "flow", kFlowXsd },
			{ "flow-presets", kFlowPresetsSchema }, { "flow-feedback", kFlowFeedbackSchema }, { "test-set", kTestSetSchema },
		};

		std::string ReadText(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		// The version a schema file on disk says it is: x-rs-version in JSON, version="N" on the XSD's root; 0 when unknown.
		int VersionOf(const std::string& text)
		{
			const Json parsed = Json::parse(text, nullptr, false);
			if (parsed.is_object())
				return parsed.value("x-rs-version", parsed.value("version", 0));
			std::smatch match;
			static const std::regex xsdVersion("<xs:schema[^>]*version=\"([0-9]+)\"");
			if (std::regex_search(text, match, xsdVersion) && match[1].length() <= 9)
				return std::stoi(match[1].str());   // a longer number would not fit an int: unknown, not a throw
			return 0;
		}

		const Json* Resolve(const Json& root, const Json& schema)
		{
			// Only references inside the same schema ("#/$defs/suite"): the ones these schemas use.
			if (!schema.is_object() || !schema.contains("$ref") || !schema["$ref"].is_string())
				return &schema;
			const std::string reference = schema["$ref"].get<std::string>();
			if (reference.rfind("#/", 0) != 0)
				return &schema;
			const Json::json_pointer pointer(reference.substr(1));
			return root.contains(pointer) ? &root.at(pointer) : &schema;
		}

		void CollectMissing(const Json& root, const Json& schemaIn, const Json& document, const std::string& at, std::vector<std::string>& missing, int depth)
		{
			if (depth > 32)
				return;
			const Json& schema = *Resolve(root, schemaIn);
			if (!schema.is_object())
				return;
			if (document.is_object())
			{
				for (const Json& key : schema.value("required", Json::array()))
					if (key.is_string() && !document.contains(key.get<std::string>()))
						missing.push_back(at + "/" + key.get<std::string>());
				const Json properties = schema.value("properties", Json::object());
				for (auto item = document.begin(); item != document.end(); ++item)
				{
					if (properties.contains(item.key()))
						CollectMissing(root, properties[item.key()], item.value(), at + "/" + item.key(), missing, depth + 1);
					else if (schema.contains("additionalProperties") && schema["additionalProperties"].is_object())
						CollectMissing(root, schema["additionalProperties"], item.value(), at + "/" + item.key(), missing, depth + 1);
				}
			}
			else if (document.is_array() && schema.contains("items"))
				for (std::size_t index = 0; index < document.size(); ++index)
					CollectMissing(root, schema["items"], document[index], at + "/" + std::to_string(index), missing, depth + 1);
		}
	}

	const std::vector<SchemaKind>& SchemaKinds()
	{
		static const std::vector<SchemaKind> kinds = {
			{ "settings", "settings.schema.json", "Every app setting by key, never a secret", { "UserData/settings.json", "Settings › Mode & Git › Export settings" } },
			{ "sessions", "sessions.schema.json", "Sessions made by hand, the active one, each session's Code section and tabs", { "UserData/sessions.json" } },
			{ "prompts", "prompts.schema.json", "The My PRs packet prompts per flow and the prompts sent lately", { "UserData/prompts.json" } },
			{ "pr-checks", "pr-checks.schema.json", "PR check findings hidden or accepted, per branch", { "UserData/pr-checks.json" } },
			{ "walkthrough", "walkthrough.schema.json", "The Walkthrough's read parts and step, per repository", { "UserData/walkthrough.json" } },
			{ "wiki", "wiki.schema.json", "The Wiki page shown and closed folders, per repository", { "UserData/wiki.json" } },
			{ "test-suite", "test-suite.schema.json", "Integration test suites: $defs/suiteFile is an rs-testsuite/1 file (steps with \"do\"), $defs/suite the editor's stored shape",
				{ "UserData/test-suites.json", "<repository>/.redsquirrel/tests/*.json" } },
			{ "static-report", "static-report.schema.json", "One run of the static checks", { "Reports/<repository>/static-*.json", "rs static --format json" } },
			{ "packet", "packet.schema.json", "A My PRs packet as data: branch, flow, header, sections, footer", { "Reports/<repository>/packet-*.json" } },
			{ "report-index", "report-index.schema.json", "The list of reports in a repository's Reports folder", { "Reports/<repository>/index.json" } },
			{ "rules", "rules.schema.json", "The rules: limits, severities, the team's own code and pull request rules, locked team rules, and the guideline cards",
				{ "<repository>/.redsquirrel/rules.json", "UserData/rules.json" } },
			{ "pr-checklist", "pr-checklist.schema.json", "The review checklist per pull request: each guideline card open, ok or not ok, with a note",
				{ "UserData/pr-checklist.json" } },
			{ "guideme", "guideme.schema.json", "Guide me: per repository and route, the steps done or skipped with a note each", { "UserData/guideme.json" } },
			{ "baseline", "baseline.schema.json", "A whole-repository static run kept per branch to tell new findings from old ones", { "Reports/<repository>/baseline/<branch>.json" } },
			{ "replay", "replay.schema.json", "How Update branch replays a branch onto the latest main branch: names, conflict rules, build and test",
				{ "<repository>/.redsquirrel/replay.json", "UserData/replay.json" } },
			{ "flow", "flow.xsd", "A flow file: <APACE FileType=\"RedSquirrelFlow\"> with its nodes, links and settings (XML Schema)",
				{ "Flows/*.xml", "<repository>/.redsquirrel/flows/*.xml" } },
			{ "flow-presets", "flow-presets.schema.json", "The flow presets by section, each a flow file next to the index",
				{ "presets/index.json", "<repository>/.redsquirrel/flows/presets/index.json" } },
			{ "flow-feedback", "flow-feedback.schema.json", "A tester's rating and note per flow preset", { "UserData/flow-feedback.json" } },
			{ "flow-nodes", "flow-nodes.schema.json", "Every flow node type with its menu path, summary, description, settings and outputs, for writing flows",
				{ "Flows/*.xml", "<repository>/.redsquirrel/flows/*.xml" } },
			{ "flow-conditions", "flow-conditions.schema.json", "The condition syntax of Compare, And, Or, Not and While: <value> <operator> <text>",
				{ "Flows/*.xml", "<repository>/.redsquirrel/flows/*.xml" } },
			{ "test-steps", "test-steps.schema.json", "Every step kind of a TestBench suite and its fields; which kinds run only inside an approved suite",
				{ "UserData/test-suites.json", "<repository>/.redsquirrel/tests/*.json" } },
			{ "test-set", "test-set.schema.json", "One integration test set: setup and teardown plans, tests with preconditions, inputs and expectations, and a data table of rows",
				{ "<repository>/.redsquirrel/tests/*.testset.json", "Tests > Integration, export and import of a test set" } },
		};
		return kinds;
	}

	const SchemaKind* FindSchemaKind(const std::string& name)
	{
		const std::vector<SchemaKind>& kinds = SchemaKinds();
		const auto found = std::find_if(kinds.begin(), kinds.end(), [&name](const SchemaKind& kind) { return kind.name == name || kind.file == name; });
		return found != kinds.end() ? &*found : nullptr;
	}

	std::string SchemaId(const std::string& kind)
	{
		const SchemaKind* found = FindSchemaKind(kind);
		return ("rs-schema/" + (found != nullptr ? found->file : kind + ".schema.json"));
	}

	std::optional<std::string> SchemaText(const std::string& kind)
	{
		const SchemaKind* found = FindSchemaKind(kind);
		if (found == nullptr)
			return std::nullopt;
		if (found->name == "flow-nodes")
			return FlowNodesSchema();   // made from the registry, so it is never out of date
		if (found->name == "flow-conditions")
			return FlowConditionsSchema();
		if (found->name == "test-steps")
			return TestStepsSchema();
		for (const Embedded& embedded : kEmbedded)
			if (found->name == embedded.kind)
				return std::string(embedded.text);
		return std::nullopt;
	}

	std::string SchemaIndexJson()
	{
		using Ordered = nlohmann::ordered_json;   // version and description first, as a person reads it
		Ordered kinds = Ordered::array();
		for (const SchemaKind& kind : SchemaKinds())
			kinds.push_back(Ordered{ { "name", kind.name }, { "file", kind.file }, { "id", "rs-schema/" + kind.file }, { "description", kind.description }, { "usedBy", kind.usedBy } });
		Ordered files = Ordered::array();
		for (const UserDataArea& area : UserDataAreas())
			files.push_back(Ordered{ { "file", area.file }, { "kind", area.kind }, { "description", area.description } });
		const Ordered index = {
			{ "version", kSchemaSetVersion },
			{ "description", "The schemas of RedSquirrel's files. A file names its schema in \"$schema\" (\"rs-schema/<file>\"). "
				"Fetch one with rs schema get <kind> or the MCP tool schema." },
			{ "kinds", kinds },
			{ "userData", files },
			{ "elsewhere", Ordered::array({
				{ { "what", "Chats" }, { "where", "redsquirrel.db" }, { "why", "Kept durably by the database (conversations and their messages); not copied here." } },
				{ { "what", "Keys and tokens" }, { "where", "SecretStore" }, { "why", "Windows Credential Manager, or memory only elsewhere; never in a file." } },
				{ { "what", "Window layout" }, { "where", "UserData/layout.ini" }, { "why", "The docking layout, in ImGui's own format." } },
				{ { "what", "Appearance" }, { "where", "UserData/ui.toml" }, { "why", "Theme colours and switches, read by the theme." } },
				{ { "what", "Notebook, open tabs, recent items" }, { "where", "Autosave/<repository>/work.json" }, { "why", "Saved a few seconds after each change." } } }) },
		};
		return index.dump(1, '\t');
	}

	std::vector<std::filesystem::path> WriteSchemaFolder(const std::filesystem::path& folder, bool force)
	{
		std::vector<std::filesystem::path> written;
		const auto writeIfOlder = [&](const std::filesystem::path& file, const std::string& text)
		{
			std::error_code error;
			if (!force && std::filesystem::exists(file, error))
			{
				const std::string current = ReadText(file);
				// Same text, or a newer RedSquirrel wrote it: leave it.
				if (current == text || VersionOf(current) > VersionOf(text))
					return;
			}
			std::string problem;
			const ActionQuietScope housekeeping;   // a save of the app's own data: kept in the action log at detail level
			if (WriteFileAtomic(file, text, problem, false))
				written.push_back(file);
		};
		writeIfOlder(folder / "index.json", SchemaIndexJson());
		for (const SchemaKind& kind : SchemaKinds())
			if (const std::optional<std::string> text = SchemaText(kind.name))
				writeIfOlder(folder / kind.file, *text);
		return written;
	}

	std::vector<std::string> MissingRequiredKeys(const Json& schema, const Json& document)
	{
		std::vector<std::string> missing;
		if (!document.is_object())
		{
			missing.push_back("/ (not an object)");
			return missing;
		}
		CollectMissing(schema, schema, document, "", missing, 0);
		return missing;
	}
}

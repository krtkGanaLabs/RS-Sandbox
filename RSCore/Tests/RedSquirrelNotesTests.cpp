#include <gtest/gtest.h>

#include <fstream>

#include "RedSquirrelGitStatus.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelProcess.h"

using namespace redsquirrel;

TEST(RedSquirrelNotes, AFlowchartBecomesBoxesInLayers)
{
	std::string error;
	const GraphFigure figure = MermaidFigure("flowchart TD\n  A[\"Start here\"] --> B{ok?}\n  B -->|yes| C(Done)\n  B -.->|no| A\n", error);
	ASSERT_EQ(error, "");
	ASSERT_EQ(figure.nodes.size(), 3u);
	EXPECT_EQ(figure.nodes[0].label, "Start here");
	EXPECT_EQ(figure.nodes[1].label, "ok?");
	ASSERT_EQ(figure.edges.size(), 3u);
	EXPECT_EQ(figure.edges[1].label, "yes");
	EXPECT_TRUE(figure.edges[2].dashed);
	EXPECT_LT(figure.nodes[0].x, figure.nodes[1].x);   // in layers, left to right
	EXPECT_LT(figure.nodes[1].x, figure.nodes[2].x);
	MermaidFigure("sequenceDiagram\n  A->>B: hi\n", error);
	EXPECT_NE(error, "");   // shown as code instead
}

TEST(RedSquirrelNotes, NotesAreKeptAsMarkdownFilesWithAHeader)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_notes";
	std::filesystem::remove_all(folder);
	NoteStore notes(folder);
	const std::string imported = CleanImported("Here is the page:\n\n```markdown\n# Review: timing log\n\nTwo callers still pass the old arguments.\n\n## Findings\n```");
	EXPECT_EQ(imported.rfind("# Review: timing log", 0), 0u);
	const std::string id = notes.Save("imported", imported);
	ASSERT_NE(id, "");
	const std::vector<NoteInfo> list = notes.List();
	ASSERT_EQ(list.size(), 1u);
	EXPECT_EQ(list[0].title, "Review: timing log");
	EXPECT_EQ(list[0].kind, "imported");
	EXPECT_EQ(list[0].firstLine, "Two callers still pass the old arguments.");
	EXPECT_EQ(notes.Read(id).rfind("# Review: timing log", 0), 0u);
	EXPECT_EQ(notes.Read("../x"), "");
	EXPECT_TRUE(notes.Remove(id));
	EXPECT_TRUE(notes.List().empty());
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelNotes, ABundleIsThePagesAndSplitsBackIntoThem)
{
	const std::vector<BundlePage> pages = { { "Home", "# Home\n\nThe repo.\n\n## Map\n\n- src\n" }, { "Review", "# Review\n\nFine.\n" } };
	const std::string bundle = BundleMarkdown("llama.cpp", pages);
	EXPECT_NE(bundle.find("- [Home](#home)"), std::string::npos);
	EXPECT_NE(bundle.find("### Map"), std::string::npos);   // one level down inside the bundle
	const std::vector<BundlePage> back = SplitBundle(bundle);
	ASSERT_EQ(back.size(), 2u);
	EXPECT_EQ(back[0].title, "Home");
	EXPECT_EQ(back[0].markdown, pages[0].markdown);
	EXPECT_EQ(back[1].markdown, pages[1].markdown);
	EXPECT_EQ(SizeLabel(60000), "≈ 65K");   // rounded up, never less than the text
	EXPECT_EQ(TokensFor(400), 100u);
}

TEST(RedSquirrelNotes, AnAtlasPageReadsAsMarkdownWithLinks)
{
	AtlasPage page;
	page.title = "Colony.cpp";
	page.sentences = { "Runs the ant colony." };
	page.sections.push_back({ "uses", "Who uses this file", "", { { "file", "planner.cpp", "planner.cpp", "3 calls", "", "src/planner.cpp", 12 } }, 2, "" });
	page.layers = { { "Programs", { "editor" } }, { "Base", { "core" } } };
	const std::string text = AtlasPageToMarkdown(page);
	EXPECT_EQ(text.rfind("# Colony.cpp\n\nRuns the ant colony.", 0), 0u);
	EXPECT_NE(text.find("- [planner.cpp](src/planner.cpp#L12) · 3 calls"), std::string::npos);
	EXPECT_NE(text.find("- and 2 more"), std::string::npos);
	EXPECT_NE(text.find("```mermaid\nflowchart TD"), std::string::npos);
}

TEST(RedSquirrelGitStatus, BranchesAndCountsAreReadWithoutChangingAnything)
{
	const std::filesystem::path repo = std::filesystem::temp_directory_path() / "redsquirrel_gitstatus";
	std::filesystem::remove_all(repo);
	std::filesystem::create_directories(repo);
	const auto git = [&](const std::vector<std::string>& arguments) { ASSERT_TRUE(RunProcess("git", arguments, repo).Succeeded()); };
	std::ofstream(repo / "a.txt") << "one\n";
	git({ "init", "-q", "-b", "main" });
	git({ "config", "user.name", "Test" });
	git({ "config", "user.email", "test@example.com" });
	git({ "add", "." });
	git({ "commit", "-q", "-m", "start" });
	git({ "switch", "-q", "-c", "feature" });
	std::ofstream(repo / "a.txt") << "two\n";
	git({ "commit", "-q", "-am", "next" });
	std::ofstream(repo / "a.txt") << "three\n";   // uncommitted

	const GitSnapshot snapshot = GitStatus(repo).Read();
	EXPECT_TRUE(snapshot.repository);
	EXPECT_EQ(snapshot.branch, "feature");
	EXPECT_EQ(snapshot.base, "main");
	EXPECT_EQ(snapshot.aheadOfBase, 1);
	EXPECT_EQ(snapshot.uncommitted, 1);
	ASSERT_EQ(snapshot.local.size(), 2u);
	EXPECT_TRUE(snapshot.local[0].current || snapshot.local[1].current);
	EXPECT_FALSE(snapshot.busy);
	EXPECT_FALSE(GitStatus(std::filesystem::temp_directory_path()).Read().repository);
	std::filesystem::remove_all(repo);
}

#include "RedSquirrelPromptContexts.h"

TEST(RedSquirrelPromptContexts, TeamAndPersonalContextsWrapABrief)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_contexts";
	std::filesystem::remove_all(folder);
	PromptContextStore store(folder / "repo" / ".redsquirrel" / "prompt-contexts.json", folder / "data" / "prompt-contexts.json");
	PromptContext rules{ "", "House rules", ContextPlace::Header, "We write C++20 for machines.", true, true };
	const std::string teamId = store.Save(rules);
	ASSERT_NE(teamId, "");
	store.Save({ "", "Answer short", ContextPlace::Footer, "Answer in five lines at most.", true, false });
	store.Save({ "", "Off", ContextPlace::Header, "Not used.", false, false });
	EXPECT_EQ(store.List().size(), 3u);
	EXPECT_EQ(store.Apply("BODY"), "We write C++20 for machines.\n\nBODY\n\nAnswer in five lines at most.\n\n");
	rules.id = teamId;
	rules.team = false;   // moved to personal: it leaves the team file
	store.Save(rules);
	int team = 0;
	for (const PromptContext& context : store.List())
		team += context.team ? 1 : 0;
	EXPECT_EQ(team, 0);
	EXPECT_TRUE(store.Remove(teamId));
	EXPECT_EQ(store.List().size(), 2u);
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelNotes, AnEditedNoteKeepsItsKindAndDateAndTakesItsNewTitle)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_notes_update_test";
	std::filesystem::remove_all(folder);
	redsquirrel::NoteStore store(folder);
	const std::string id = store.Save("imported", "# First\n\nold text");
	ASSERT_FALSE(id.empty());
	EXPECT_TRUE(store.Update(id, "# Second\n\n**new** text"));
	EXPECT_EQ(store.Read(id), "# Second\n\n**new** text");
	const auto notes = store.List();
	ASSERT_EQ(notes.size(), 1u);
	EXPECT_EQ(notes[0].title, "Second");
	EXPECT_EQ(notes[0].kind, "imported");
	EXPECT_FALSE(store.Update("../escape", "x"));
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelNotes, PicturesAndLinksInAnImportedDocumentPointFromTheRepositoryRoot)
{
	const std::filesystem::path root = "/work/repo";
	const std::string markdown = "![a](images/a.png) ![b](../shots/b.png) ![c](https://x.org/c.png) ![d](/abs/d.png) ![e](../../../out.png) "
		"[tracker](../progress/T.md#top) [here](#top)";
	EXPECT_EQ(redsquirrel::PathsFromRoot(markdown, root / "docs" / "design", root),
		"![a](docs/design/images/a.png) ![b](docs/shots/b.png) ![c](https://x.org/c.png) ![d](/abs/d.png) ![e](/work/out.png) "
		"[tracker](docs/progress/T.md#top) [here](#top)");
}

// Found by the mutation sweep (tools/mutation): the parsers' prefix lengths and number reading were not pinned.
TEST(RedSquirrelGitStatus, BranchRefsKeepTheirNamesWithoutThePrefixAndReadOnlyTheDigitsOfACount)
{
	const GitBranchList list = ParseBranchRefs(
		"refs/heads/main\t[ahead 12, behind 3]\t2 days ago\t*\n"
		"refs/heads/feature/x\t[ahead 1a]\tnow\t \n"
		"refs/remotes/origin/main\t\t1 day ago\t \n"
		"refs/remotes/origin/HEAD\t\t1 day ago\t \n");
	ASSERT_EQ(list.local.size(), 2u);
	EXPECT_EQ(list.local[0].name, "main");
	EXPECT_TRUE(list.local[0].current);
	EXPECT_EQ(list.local[0].ahead, 12);
	EXPECT_EQ(list.local[0].behind, 3);
	EXPECT_EQ(list.local[0].when, "2 days ago");
	EXPECT_EQ(list.local[1].name, "feature/x");
	EXPECT_FALSE(list.local[1].current);
	EXPECT_EQ(list.local[1].ahead, 1) << "a count is decimal digits; what follows them is ignored";
	ASSERT_EQ(list.remote.size(), 1u);
	EXPECT_EQ(list.remote[0].name, "origin/main");
	EXPECT_TRUE(list.remote[0].remote);
}

TEST(RedSquirrelGitStatus, ABranchNameGoesToItsRemoteCopyOnlyWhenOneExistsAndItIsNotAlreadyQualified)
{
	const std::filesystem::path repo = std::filesystem::temp_directory_path() / "redsquirrel_preferremote";
	std::filesystem::remove_all(repo);
	std::filesystem::create_directories(repo);
	const auto git = [&](const std::vector<std::string>& arguments) { ASSERT_TRUE(RunProcess("git", arguments, repo).Succeeded()); };
	std::ofstream(repo / "a.txt") << "one\n";
	git({ "init", "-q", "-b", "main" });
	git({ "config", "user.name", "Test" });
	git({ "config", "user.email", "test@example.com" });
	git({ "add", "." });
	git({ "commit", "-q", "-m", "start" });
	git({ "update-ref", "refs/remotes/origin/feature", "HEAD" });
	git({ "update-ref", "refs/remotes/origin/origin/odd", "HEAD" });
	git({ "update-ref", "refs/remotes/origin/refs/odd", "HEAD" });
	git({ "update-ref", "refs/remotes/origin/HEAD2", "HEAD" });

	EXPECT_EQ(PreferRemoteBranch(repo, "feature"), "origin/feature") << "a remote copy exists";
	EXPECT_EQ(PreferRemoteBranch(repo, "main"), "main") << "no origin/main";
	EXPECT_EQ(PreferRemoteBranch(repo, ""), "");
	EXPECT_EQ(PreferRemoteBranch(repo, "origin/feature"), "origin/feature");
	EXPECT_EQ(PreferRemoteBranch(repo, "origin/odd"), "origin/odd") << "already qualified: not looked up again as origin/origin/odd";
	EXPECT_EQ(PreferRemoteBranch(repo, "refs/odd"), "refs/odd") << "a full ref name is left alone";
	EXPECT_EQ(PreferRemoteBranch(repo, "HEAD2"), "HEAD2") << "HEAD is never looked up as a remote branch";
	std::filesystem::remove_all(repo);
}

#include "GUI_RedSquirrelCodeOverlays.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <sstream>

#include "GUI_RedSquirrelCitation.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		int Rank(const StaticFinding& finding)
		{
			const std::string severity = FindingSeverity(finding);   // a rule may have changed it from the catalogue's
			return (severity == "error" ? 2 : severity == "warning" ? 1 : 0);
		}

		Token ToneOf(int rank)
		{
			return (rank == 2 ? Token::Error : rank == 1 ? Token::Warning : Token::Info);
		}

		bool InTests(const AtlasRow& row)
		{
			std::string where = row.relPath.empty() ? row.name : row.relPath;
			std::transform(where.begin(), where.end(), where.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return (where.find("test") != std::string::npos);
		}

		std::string ShortName(const std::string& name)
		{
			const std::size_t split = name.rfind("::");
			return (split == std::string::npos ? name : name.substr(split + 2));
		}
	}

	float GUI_RedSquirrelCodeOverlays::RailWidth(const RedSquirrelTheme& theme, float available) const
	{
		if (!shown || available < theme.metrics.Scaled(520.0f))
			return 0.0f;   // too narrow: the code keeps the room
		return ((std::min)(theme.metrics.Scaled(280.0f), available * 0.3f));
	}

	void GUI_RedSquirrelCodeOverlays::Mark(FileFindings& file) const
	{
		file.marks.clear();
		for (const StaticFinding& finding : file.findings)
		{
			const int rank = Rank(finding);
			const auto found = file.marks.find(finding.line);
			if (found == file.marks.end() || rank > (found->second == Token::Error ? 2 : found->second == Token::Warning ? 1 : 0))
				file.marks[finding.line] = ToneOf(rank);
		}
	}

	void GUI_RedSquirrelCodeOverlays::SetRoot(const std::filesystem::path& folder)
	{
		if (folder == root)
			return;
		root = folder;
		fromRun.clear();
		checkedHere.clear();
		checkMessages.clear();
		runRead.reset();
	}

	bool GUI_RedSquirrelCodeOverlays::SameRoot(const std::string& folder) const
	{
		const auto plain = [](std::filesystem::path path)
		{
			std::string text = path.lexically_normal().generic_string();
			while (text.size() > 1 && text.back() == '/')
				text.pop_back();
			return text;
		};
		return (!folder.empty() && !root.empty() && plain(folder) == plain(root));
	}

	void GUI_RedSquirrelCodeOverlays::TakeChecked()
	{
		if (!checking)
			return;
		CheckedFile checked;
		{
			std::lock_guard<std::mutex> lock(checking->result->mutex);
			if (!checking->result->ready)
				return;
			checked = std::move(checking->result->value);
		}
		const std::string key = checking->key;
		const bool sameFolder = (key == Key(checking->relPath));   // a repository switched meanwhile drops the answer
		checking.reset();
		if (!checked.message.empty())
		{
			if (sameFolder)
				checkMessages[key] = checked.message;
			return;
		}
		FileFindings file;
		file.findings = std::move(checked.findings);
		file.known = true;
		file.source = "checked now";
		file.written = checked.written;
		Mark(file);
		if (sameFolder)
			checkedHere[key] = std::move(file);
	}

	const GUI_RedSquirrelCodeOverlays::FolderFindings& GUI_RedSquirrelCodeOverlays::FindingsUnder(const std::string& folder)
	{
		const std::shared_ptr<const StaticRun> run = lastRun ? lastRun() : nullptr;
		if (run != folderRunRead)
		{
			folderRunRead = run;
			folderFromRun.clear();
		}
		const std::string key = Key(folder);
		if (const auto cached = folderFromRun.find(key); cached != folderFromRun.end())
			return cached->second;
		FolderFindings found;
		if (run != nullptr && SameRoot(run->root))
		{
			const std::string prefix = folder.empty() || folder == "." ? std::string() : folder + "/";
			std::map<std::string, std::size_t> byFile;
			for (const StaticFinding& finding : run->findings)
				if (finding.path.compare(0, prefix.size(), prefix) == 0)
					++byFile[finding.path];
			for (const auto& [path, count] : byFile)
			{
				found.count += count;
				found.files.emplace_back(path, count);
			}
			std::sort(found.files.begin(), found.files.end(), [](const auto& left, const auto& right)
				{ return (left.second != right.second ? left.second > right.second : left.first < right.first); });
			// A run over another folder says nothing of this one; a run over the whole repository says it is clean.
			found.known = found.count > 0 || (run->scope.rfind("Repository", 0) == 0 && !run->cancelled);
			if (found.known)
				found.source = "last run " + run->started;
		}
		return (folderFromRun[key] = std::move(found));
	}

	const GUI_RedSquirrelCodeOverlays::FileFindings& GUI_RedSquirrelCodeOverlays::Findings(const std::string& relPath)
	{
		TakeChecked();
		const std::string key = Key(relPath);
		if (const auto here = checkedHere.find(key); here != checkedHere.end())
		{
			// Checked here and not edited since: newer than any run. An edit drops it, so Check this file comes back.
			std::error_code error;
			const std::filesystem::file_time_type written = std::filesystem::last_write_time(root / std::filesystem::path(relPath), error);
			if (!error && written == here->second.written)
				return here->second;
			checkedHere.erase(here);
		}
		// The last run: read again when a newer one is on show. Only a run over this folder counts; a file it did not
		// list is clean only when it went over the whole repository to the end (not cancelled, not imported from elsewhere).
		const std::shared_ptr<const StaticRun> run = lastRun ? lastRun() : nullptr;
		if (run != runRead)
		{
			runRead = run;
			fromRun.clear();
		}
		const auto cached = fromRun.find(key);
		if (cached != fromRun.end())
			return cached->second;
		FileFindings file;
		if (run != nullptr && SameRoot(run->root))
		{
			for (const StaticFinding& finding : run->findings)
				if (finding.path == relPath)
					file.findings.push_back(finding);
			file.known = !file.findings.empty() || (run->scope.rfind("Repository", 0) == 0 && !run->cancelled);   // "Repository <name>"
			if (file.known)
				file.source = "last run " + run->started;
		}
		Mark(file);
		return (fromRun[key] = std::move(file));
	}

	bool GUI_RedSquirrelCodeOverlays::Checked(const std::string& relPath)
	{
		return Findings(relPath).known;
	}

	std::string GUI_RedSquirrelCodeOverlays::CheckNow(const std::string& relPath)
	{
		constexpr std::uintmax_t kLargest = 1024 * 1024;   // larger files wait for a run in the Tests place
		TakeChecked();
		if (relPath.empty() || root.empty())
			return "No file to check";
		if (checking)
			return ("Still checking " + checking->relPath);
		const std::string key = Key(relPath);
		const std::filesystem::path file = root / std::filesystem::path(relPath);
		const std::filesystem::path projectRoot = root;
		checkMessages.erase(key);
		// Everything that touches the disk runs on the worker, so the click never stops the frame: the size and time of the
		// file, the merged rules (built-in, team, personal, at the Team level) and the file itself. The rail says "checking..." meanwhile.
		const auto slot = std::make_shared<CheckedSlot>();
		SubmitOptions options;
		options.key = "overlays.check:" + key;
		options.lane = TaskLane::Interactive;   // a click that waits for its answer: never behind an index run
		TaskHub::Instance().Submit("Check file", TaskKind::Checks, [slot, file, relPath, projectRoot](TaskContext&)
		{
			const auto check = [&]
			{
			CheckedFile checked;
			std::error_code error;
			const std::uintmax_t size = std::filesystem::file_size(file, error);
			checked.written = std::filesystem::last_write_time(file, error);
			if (error)
			{
				checked.message = "Could not read " + relPath + ". Check that the file still exists.";
				return checked;
			}
			if (size > kLargest)
			{
				checked.message = "Over 1 MB: run the checks from the Tests place";
				return checked;
			}
			const RuleSet rules = LoadRules(projectRoot, UserDataFolder());
			std::ifstream in(file, std::ios::binary);
			std::ostringstream text;
			text << in.rdbuf();
			checked.findings = CheckSource(relPath, text.str(), rules.ChecksUpTo(1), &rules);
			return checked;
			};
			CheckedFile outcome = check();
			std::lock_guard<std::mutex> lock(slot->mutex);
			slot->value = std::move(outcome);
			slot->ready = true;
		}, options);
		checking = Pending{ key, relPath, slot };
		return {};
	}

	const std::map<int, Token>& GUI_RedSquirrelCodeOverlays::GutterMarks(const std::string& relPath)
	{
		static const std::map<int, Token> none;
		if (!shown || relPath.empty())
			return none;
		return Findings(relPath).marks;
	}

	void GUI_RedSquirrelCodeOverlays::DrawUses(const RedSquirrelTheme& theme, const char* title, const std::vector<const AtlasRow*>& rows, const char* id)
	{
		constexpr std::size_t kShown = 5;
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		ImGui::TextUnformatted(title);
		ImGui::SameLine();
		TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%zu", rows.size());
		ImGui::PushID(id);
		for (std::size_t index = 0; index < rows.size() && index < kShown; ++index)
		{
			const AtlasRow& row = *rows[index];
			ImGui::PushID(static_cast<int>(index));
			const std::string label = row.label.empty() ? ShortName(row.name) : row.label;
			if (Link(theme, "##use", label.c_str()) && openName && !row.name.empty())
				openName(row.name);
			if (ImGui::IsItemHovered() && !row.relPath.empty())
				ImGui::SetTooltip("%s%s", row.relPath.c_str(), row.line > 0 ? (":" + std::to_string(row.line)).c_str() : "");
			ImGui::PopID();
		}
		if (rows.size() > kShown)
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "and %zu more", rows.size() - kShown);
		ImGui::PopID();
	}

	void GUI_RedSquirrelCodeOverlays::DrawRail(const RedSquirrelTheme& theme, View view, const std::string& relPath, const std::string& symbol, int line,
		ImVec2 size, const std::function<void(int)>& goLine)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(theme.Get(Token::Surface1)));
		ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme.metrics.Scaled(10.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Space(3), theme.metrics.Space(3)));
		const bool open = ImGui::BeginChild("##contextRail", size, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
		ImGui::PopStyleVar(2);
		ImGui::PopStyleColor();
		if (!open || relPath.empty())
		{
			if (open)
				TextColoredWrapped(muted, "Open a file to see its context.");
			ImGui::EndChild();
			return;
		}
		railFile = relPath;
		ImGui::PushID(relPath.c_str());
		// What it is: the symbol at the line, else the file, and where.
		const std::string fileName = std::filesystem::path(relPath).filename().string();
		ImGui::TextUnformatted(symbol.empty() ? fileName.c_str() : ShortName(symbol).c_str());
		TextColoredWrapped(muted, "%s%s", symbol.empty() ? relPath.c_str() : fileName.c_str(), line > 0 ? (":" + std::to_string(line)).c_str() : "");
		const bool inChange = !session.label.empty() && session.files.count(relPath) > 0;
		if (!session.label.empty())
			TextColoredWrapped(ToVec4(theme.Get(inChange ? Token::Accent : Token::TextMuted)), inChange ? ICON_FA_CODE_PULL_REQUEST "  Changed in %s" : "Not changed in %s",
				session.label.c_str());

		// The jumps between the two views, on top so they are found at once.
		if (view == View::Code && inChange && openInDiff)
		{
			if (ChipButton(theme, ICON_FA_CODE_COMPARE "  Open in diff##railDiff"))
				openInDiff(session.branch, relPath, line);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("The pull request's diff of this file, at this line.");
		}
		else if (view == View::Diff && openAtTip)
		{
			if (ChipButton(theme, ICON_FA_CODE "  Open at tip##railTip"))
				openAtTip(relPath, line);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("The file as it is now, in the Code view.");
		}

		// Findings: the static checks on this file.
		const FileFindings& file = Findings(relPath);
		railFindings = file.findings.size();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		ImGui::Separator();
		ImGui::TextUnformatted("Findings");
		ImGui::SameLine();
		const bool checkingThis = checking.has_value() && checking->key == Key(relPath);
		if (checkingThis)
			TextColoredWrapped(muted, "checking...");
		else if (file.known)
			TextColoredWrapped(muted, "%zu · %s", file.findings.size(), file.source.c_str());
		else
			TextColoredWrapped(muted, "not checked");
		if (!checkingThis && file.source != "checked now")
		{
			ImGui::BeginDisabled(checking.has_value());
			if (ChipButton(theme, ICON_FA_MAGNIFYING_GLASS "  Check this file##railCheck"))
				CheckNow(relPath);
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Run the static checks (Team level) on this file now, offline. Up to 1 MB.");
		}
		if (const auto message = checkMessages.find(Key(relPath)); message != checkMessages.end())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", message->second.c_str());
		for (std::size_t index = 0; index < file.findings.size() && index < 8; ++index)
		{
			const StaticFinding& finding = file.findings[index];
			ImGui::PushID(static_cast<int>(index));
			const Token tone = ToneOf(Rank(finding));
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
			const std::string row = std::to_string(finding.line) + "  " + finding.message;
			const bool clicked = MotionSelectable(("##finding" + std::to_string(index)).c_str(), finding.line == line, 0,
				ImVec2(0.0f, ImGui::GetTextLineHeight()));
			ImGui::PopStyleColor();
			ImGui::SameLine(theme.metrics.Space(3));
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextUnformatted(row.c_str());
			ImGui::PopTextWrapPos();
			if (!finding.citation.Empty())
			{
				// The team document the rule enforces, under the finding.
				ImGui::Indent(theme.metrics.Space(3));
				CitationLink(theme, finding.citation, std::to_string(index));
				ImGui::Unindent(theme.metrics.Space(3));
			}
			if (clicked && goLine)
				goLine(finding.line);
			ImGui::PopID();
		}
		if (file.findings.size() > 8)
			TextColoredWrapped(muted, "and %zu more", file.findings.size() - 8);

		// Callers and tests: from the symbol's page when there is one, else the file's.
		const AtlasPage* page = nullptr;
		if (pageFor)
		{
			if (!symbol.empty())
				page = pageFor("symbol:" + symbol);
			if (page == nullptr || !page->error.empty())
				page = pageFor("file:" + relPath);
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		ImGui::Separator();
		if (page == nullptr)
		{
			WaitingSpec waiting;
			waiting.key = "codeCallersWait";
			waiting.needsIndex = true;
			waiting.what = "Reading the index";
			waiting.lines = 1;
			waiting.retry = false;   // the index answers by itself; nothing here to start again
			WaitingBlock(theme, waiting);
		}
		else
		{
			std::vector<const AtlasRow*> callers;
			std::vector<const AtlasRow*> tests;
			bool testsKnown = false;
			for (const AtlasSection& section : page->sections)
				if (section.id == "used_by")
					for (const AtlasRow& row : section.rows)
					{
						if (row.label == "Tests")
						{
							testsKnown = true;   // the index's own count of tests, as a row of its own
							continue;
						}
						(InTests(row) ? tests : callers).push_back(&row);
					}
			DrawUses(theme, "Callers", callers, "##callers");
			// Tests reaching it: only when the index knows any test that uses it; otherwise the row stays hidden.
			if (!tests.empty() || testsKnown)
				DrawUses(theme, "Tests reaching", tests, "##tests");
		}

		// The story criterion this serves, in a pull request's session.
		if (session.pullRequest && criterionFor)
		{
			const std::string criterion = criterionFor(session.branch, relPath, symbol);
			if (!criterion.empty())
			{
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
				ImGui::Separator();
				TextColoredWrapped(muted, "Serves story criterion");
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(criterion.c_str());
				ImGui::PopTextWrapPos();
			}
		}
		ImGui::PopID();
		ImGui::EndChild();
	}
}

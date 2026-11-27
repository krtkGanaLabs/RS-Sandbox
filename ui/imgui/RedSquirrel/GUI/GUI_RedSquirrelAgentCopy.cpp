#include "GUI_RedSquirrelAgentCopy.h"
#include "RedSquirrelClipboard.h"
#include "RedSquirrelSlowScope.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <thread>
#include <vector>

#include "GUI_RedSquirrelAgentCard.h"
#include "GUI_RedSquirrelAgentSend.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelReviewKit.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelAgentContext.h"
#include "RedSquirrelAgentCopyLedger.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelWorkState.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		constexpr double kFreshSeconds = 30.0;

		using Slot = AgentCopySlot;

		// One copy being made: the clipboard is written at once; the packet for Send to is built on the Interactive lane and adopted by
		// AgentCopyPump on the UI thread when it is done. A newer copy replaces an older one that is still running.
		struct PutJob
		{
			std::atomic<bool> done{ false };
			AgentSendPrepared prepared;
		};

		struct Pending
		{
			std::shared_ptr<PutJob> job;
			std::string kind;
			ImGuiID button = 0;   // 0: the agent.copy action, no button
		};

		struct State
		{
			Pending putting;
			RedSquirrelBridge* bridge = nullptr;
			std::map<std::string, Slot> slots;                 // by the arguments, depth included
			std::map<std::string, std::string> tags;           // tag -> slot key
			std::set<std::string> copyWhenReady;               // slot keys the action wants on the clipboard
			int serial = 0;
			std::map<ImGuiID, int> depths;                     // 0 Small, 1 Large, per button
			std::map<ImGuiID, int> goals;                      // 0 Review, 1 Test, per button (pull request packets only)
			std::map<ImGuiID, double> copiedAt;                // per button, for its short confirmation
			std::string lastKind;
			AgentCopyLedger ledger;                            // how each agent.copy ended: ok, or why not
			std::map<std::uint64_t, std::string> keyedWrites;  // clipboard write sequence -> the agent.copy key waiting for its result
			std::map<std::string, std::uint64_t> tagSequence;  // tag -> the ask's sequence number: only the newest ask may write the clipboard
			std::string latestKey;                             // the key of the newest ask
			std::uint64_t askSequence = 0;                     // the newest agent.copy ask
			std::uint64_t writeSequence = 0;                   // the newest clipboard write, of any caller
			std::uint64_t rewriteSequence = 0;                 // the write that put the text back after an older packet replaced it
			std::string rewriteReason;                         // what was found then, for the log line when the write reports back
			std::string watchText;                             // what the newest write put there; checked for a short while after it was verified
			int watchFrames = 0;
			int watchRewrites = 0;
		};

		constexpr int kWatchFrames = 180;                      // about three seconds after a write, the text is checked again now and then
		constexpr int kWatchEvery = 20;                        // frames between two checks (reading opens the system clipboard)
		constexpr double kAnswerSeconds = 25.0;                // the script waits 30 s for the clipboard; say why before that

		double WallSeconds()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		std::string ShortKey(const std::string& key)
		{
			return key.size() > 160 ? key.substr(0, 160) + "..." : key;
		}

		State& Shared()
		{
			static State state;
			return state;
		}

		Slot& Ask(const std::string& key, const Json& arguments)
		{
			State& state = Shared();
			Slot& slot = state.slots[key];
			const double now = ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : 0.0;
			const bool stale = !slot.waiting && now - slot.asked > kFreshSeconds;
			if (stale && state.bridge != nullptr)
			{
				const std::string tag = "agentcopy:" + std::to_string(++state.serial);
				state.tags[tag] = key;
				state.tagSequence[tag] = state.askSequence;   // AgentCopyStart counted it just before
				slot.waiting = true;
				slot.asked = now;
				state.bridge->RunCommand("agent_context", arguments, tag, true);
			}
			return slot;
		}

		std::string TokenText(int tokens)
		{
			if (tokens < 1000)
				return ("\xE2\x89\x88 " + std::to_string(tokens < 100 ? tokens : (tokens + 5) / 10 * 10) + " tokens");
			char text[32];
			std::snprintf(text, sizeof(text), "\xE2\x89\x88 %.1fK tokens", static_cast<double>(tokens) / 1000.0);
			return text;
		}

		// Windows refuses the clipboard while another program has it open (clipboard history, remote desktop). The write therefore never
		// happens on the UI thread: the clipboard writer (RedSquirrelClipboard) retries on a thread of its own, reads the text back and
		// reports; HandleClipboardResults, on the UI thread, only looks at those reports.
		std::uint64_t SetClipboard(const std::string& raw);
		void HandleClipboardResults(State& state);

		// Queues the text. Valid UTF-8 only: Windows turns a stray byte into U+FFFD, the read-back then never equals the text, and the copy would be
		// "retried" for ten seconds or more. Returns the write's sequence number; where the platform writes at once, the result is taken before returning.
		std::uint64_t SetClipboard(const std::string& raw)
		{
			const std::string text = ToValidUtf8(raw);
			State& state = Shared();
			state.watchText = text;   // a newer write replaces a retry or a check of an older one: only the latest text may be on the clipboard
			state.watchFrames = 0;    // the check starts when the write reports that it took
			state.watchRewrites = 0;
			state.writeSequence = ClipboardWrite(text);
			HandleClipboardResults(state);
			return state.writeSequence;
		}

		void HandleClipboardResults(State& state)
		{
			ClipboardWriteResult result;
			while (ClipboardTakeResult(result))
			{
				const bool verified = (result.outcome.verified && !result.superseded);
				if (result.sequence == state.writeSequence && result.outcome.verified)
					state.watchFrames = kWatchFrames;
				const auto keyed = state.keyedWrites.find(result.sequence);
				if (keyed != state.keyedWrites.end())
				{
					const std::string key = keyed->second;
					state.keyedWrites.erase(keyed);
					const std::string size = " (" + std::to_string(result.bytes) + " bytes) for " + ShortKey(key);
					if (result.superseded)
					{
						Log(LogLevel::Info, "agent.copy: clipboard write replaced by a newer one" + size);
						state.ledger.Superseded(key);
					}
					else
					{
						Log(verified ? LogLevel::Info : LogLevel::Warning, std::string("agent.copy: clipboard ")
							+ (verified ? "written, clipboard verified" : "not written, " + result.outcome.note + ", gave up after " + std::to_string(result.outcome.attempts) + " tries") + size);
						state.ledger.Written(key, verified, "the clipboard stayed busy for 10 s (another program holds it)");
					}
				}
				if (result.sequence == state.rewriteSequence && result.sequence != 0)
				{
					state.rewriteSequence = 0;
					Log(LogLevel::Warning, "agent.copy: clipboard " + state.rewriteReason + " after the write (" + std::to_string(result.bytes) + " bytes were set); "
						+ (verified ? "written again, verified" : "written again, not verified"));
				}
			}
		}

		// The text that goes to the clipboard: the prompt contexts' headers and footers around the packet, the page request (when
		// asked for) at its end. The "Content id:" line stays last, so the text is still split by the packet code (and the id is of the
		// packet, which these additions are not part of).
		std::string ClipboardText(const std::string& markdown, const std::string& pageRequest)
		{
			return AgentClipboardText(markdown, pageRequest, [](const std::string& body) { return WrapBrief(body); });
		}

		// Starts the copy of a slot. The clipboard write is queued here, at once (a script waits for the text to be there);
		// only the packet for Send to is built by a job, and adopted by AgentCopyPump when it is done.
		void Put(const Slot& slot, const std::string& kind, ImGuiID button, const std::string& pageRequest = std::string(), const std::string& actionKey = std::string())
		{
			AgentSendCopy copy;
			copy.markdown = slot.markdown;
			copy.title = slot.title;
			copy.kind = slot.kind;
			copy.depth = slot.depth;
			copy.tokens = slot.tokens;
			copy.notIncluded = slot.notIncluded;
			copy.origin = slot.origin;
			copy.notes = slot.notes;
			State& state = Shared();
			const std::string text = ClipboardText(slot.markdown, pageRequest);
			const std::uint64_t written = SetClipboard(text);
			if (!actionKey.empty())
			{
				Log(LogLevel::Info, "agent.copy: clipboard write queued (" + std::to_string(text.size()) + " bytes) for " + ShortKey(actionKey));
				state.keyedWrites[written] = actionKey;
				HandleClipboardResults(state);   // a platform that writes at once has its result already
			}
			{
				const SlowScope slow("remember prompt", SlowKind::Wait);
				WorkState::Instance().RememberPrompt("agent", text);   // Memory lists it under Recent prompts (memory only; the file is saved later)
			}
			state.lastKind = kind;
			if (button != 0)
				state.copiedAt[button] = ImGui::GetTime();
			const std::shared_ptr<PutJob> job = std::make_shared<PutJob>();
			Pending& pending = state.putting;
			pending.job = job;
			pending.kind = kind;
			pending.button = button;
			SubmitOptions options;
			options.lane = TaskLane::Interactive;
			TaskHub::Instance().Submit("Copy to agent", TaskKind::Export, [job, copy](TaskContext&)
			{
				try
				{
					// The same text is what "Send to" builds its packet from, so the clipboard and the packet carry one content id.
					job->prepared = AgentSendPrepare(copy);
				}
				catch (...)
				{
				}
				job->done.store(true);
			}, options);
		}

		// On the UI thread, when the job is done: the packet for Send to.
		void FinishPut()
		{
			State& state = Shared();
			Pending pending = std::move(state.putting);
			state.putting = Pending();
			AgentSendAdopt(std::move(pending.job->prepared));
		}

		// The slot of a thing at one size: made at once for a text the app builds itself (extras.local), else asked from agent_context when it
		// is older than kFreshSeconds. The answer keeps showing while a newer one is on its way.
		Slot& SlotFor(const std::string& cacheId, bool large, bool goalTest, const std::function<Json()>& arguments, const AgentCopyExtras& extras)
		{
			State& state = Shared();
			const std::string key = cacheId + "|" + (large ? "large" : "small") + (goalTest ? "|test" : "");
			Slot& slot = state.slots[key];
			const double now = ImGui::GetTime();
			if (!slot.waiting && now - slot.asked > kFreshSeconds && extras.local)
			{
				// A text the app makes itself: no command, so the slot is ready at once.
				slot = Slot();
				slot.asked = now;
				slot.ok = true;
				slot.markdown = extras.local(large);
				slot.kind = extras.saveName.empty() ? std::string("local") : extras.saveName;
				slot.depth = large ? "large" : "small";
				slot.tokens = static_cast<int>(slot.markdown.size() / 4);
			}
			else if (!slot.waiting && now - slot.asked > kFreshSeconds)
			{
				Json asked = arguments();
				asked["depth"] = large ? "large" : "small";
				if (goalTest)
					asked["goal"] = "test";
				if (state.bridge != nullptr)
				{
					const std::string tag = "agentcopy:" + std::to_string(++state.serial);
					state.tags[tag] = key;
					slot.waiting = true;
					slot.asked = now;
					state.bridge->RunCommand("agent_context", asked, tag, true);
				}
			}
			return slot;
		}
	}

	namespace
	{
		// After a write took: some other program (clipboard history, a sync tool) can put older text back a moment later. The text the
		// newest write set is read again every few frames for about three seconds; when an older RedSquirrel packet replaced it, it is
		// written once more and the reason is logged; anything else on the clipboard is left alone. A newer write (any caller) restarts this with its own text.
		void WatchClipboard(State& state)
		{
			if (state.watchFrames <= 0 || state.watchText.empty())
				return;
			--state.watchFrames;
			if (state.watchFrames % kWatchEvery != 0)
				return;
			const char* now = ImGui::GetClipboardText();
			if (now != nullptr && state.watchText == now)
				return;
			const std::string found = (now == nullptr) ? std::string("could not be read") : "held " + std::to_string(std::strlen(now)) + " bytes of other text";
			// Only our own older packet (or an unreadable clipboard) is replaced: text the person or another program copied stays.
			const bool ourOlderText = (now == nullptr) || (std::string(now).find("# Context from RedSquirrel") != std::string::npos);
			if (!ourOlderText)
			{
				Log(LogLevel::Info, "agent.copy: clipboard " + found + " after the write; left alone (copied by someone else)");
				state.watchFrames = 0;
				return;
			}
			if (state.watchRewrites >= 1)
			{
				Log(LogLevel::Warning, "agent.copy: clipboard " + found + " again after the rewrite; given up");
				state.watchFrames = 0;
				return;
			}
			++state.watchRewrites;
			state.watchFrames = 0;   // the check starts again when the rewrite is verified
			state.rewriteReason = found;
			state.rewriteSequence = ClipboardWrite(state.watchText);
			state.writeSequence = state.rewriteSequence;
			HandleClipboardResults(state);
		}
	}

	void AgentCopyPump()
	{
		if (Shared().putting.job != nullptr && Shared().putting.job->done.load())
			FinishPut();
		State& state = Shared();
		HandleClipboardResults(state);   // before the ledger expires a copy whose clipboard write just reported
		for (const std::string& key : state.ledger.Expire(WallSeconds(), kAnswerSeconds))
		{
			state.copyWhenReady.erase(key);
			Log(LogLevel::Warning, "agent.copy: no answer from agent_context after " + std::to_string(static_cast<int>(kAnswerSeconds)) + " s for " + ShortKey(key));
		}
		WatchClipboard(state);
	}

	void AttachAgentCopy(RedSquirrelBridge& bridge)
	{
		Shared().bridge = &bridge;
	}

	void AgentCopyOnEvent(const Event& event)
	{
		if (event.type != EventType::CommandRun || event.ctxStr.rfind("agentcopy:", 0) != 0)
			return;
		State& state = Shared();
		const auto tag = state.tags.find(event.ctxStr);
		if (tag == state.tags.end())
		{
			Log(LogLevel::Warning, "agent.copy: answer " + event.ctxStr + " has no tag (ok=" + std::string(event.ok ? "yes" : "no") + ")");
			return;
		}
		const std::string key = tag->second;
		state.tags.erase(tag);
		const auto sequenceOfAsk = state.tagSequence.find(event.ctxStr);
		const std::uint64_t askedAs = (sequenceOfAsk == state.tagSequence.end()) ? state.askSequence : sequenceOfAsk->second;
		if (sequenceOfAsk != state.tagSequence.end())
			state.tagSequence.erase(sequenceOfAsk);
		if (askedAs < state.askSequence && state.copyWhenReady.count(key) != 0)
		{
			// A newer agent.copy was asked while this one was on its way: its answer must not write over the newer text.
			Log(LogLevel::Info, "agent.copy: answer " + event.ctxStr + " is older than the newest ask; not written, for " + ShortKey(key));
			if (key != state.latestKey)
			{
				state.copyWhenReady.erase(key);
				state.ledger.Superseded(key);
			}
			return;   // the same arguments asked again: the newer answer writes
		}
		if (state.copyWhenReady.count(key) != 0)
		{
			Log(event.ok ? LogLevel::Info : LogLevel::Warning, "agent.copy: answer " + event.ctxStr + " ok=" + (event.ok ? "yes" : "no") + (event.ok ? "" : " error=" + event.error) + " for " + ShortKey(key));
			state.ledger.Arrived(key, event.ok, event.error, WallSeconds());
		}
		Slot& slot = state.slots[key];
		slot.waiting = false;
		slot.ok = event.ok;
		slot.error = event.error;
		if (event.ok)
		{
			slot.markdown = event.text;
			slot.title = event.payload.value("title", std::string());
			slot.kind = event.payload.value("kind", std::string());
			slot.tokens = event.payload.value("tokens", 0);
			slot.budget = event.payload.value("budgetTokens", 0);
			slot.depth = event.payload.value("depth", std::string());
			slot.notes = event.payload.value("notes", std::string());
			if (event.payload.contains("origin") && event.payload["origin"].is_object())
			{
				const Json& origin = event.payload["origin"];
				slot.origin.repository = origin.value("repository", std::string());
				slot.origin.branch = origin.value("branch", std::string());
				slot.origin.commit = origin.value("commit", std::string());
				slot.origin.base = origin.value("base", std::string());
				slot.origin.baseSha = origin.value("baseSha", std::string());
			}
			slot.notIncluded.clear();
			for (const Json& line : event.payload.value("notIncluded", Json::array()))
				if (line.is_string())
					slot.notIncluded.push_back(line.get<std::string>());
		}
		if (state.copyWhenReady.erase(key) != 0 && event.ok)
			Put(slot, event.payload.value("kind", std::string()), 0, std::string(), key);
	}

	std::string AgentCopyStart(const Json& arguments)
	{
		State& state = Shared();
		if (state.bridge == nullptr)
			return "Copy to agent is not ready yet";
		Json asked = arguments;
		if (!asked.contains("depth"))
			asked["depth"] = "small";
		const std::string key = asked.dump();
		Slot& slot = state.slots[key];
		slot.asked = -1000.0;   // always fresh for an action
		slot.waiting = false;   // an answer still on its way is replaced by this ask
		state.copyWhenReady.insert(key);
		++state.askSequence;
		state.latestKey = key;
		state.ledger.Begin(key, WallSeconds());
		Log(LogLevel::Info, "agent.copy: ask " + ShortKey(key));
		Ask(key, asked);
		return std::string();
	}

	// The "context" source: exactly the items of the Ask panel's "In context" list (title, text), in front of an envelope,
	// nothing else. Put on the clipboard and returned.
	std::string AgentCopyContext(const std::vector<std::pair<std::string, std::string>>& items, const std::string& sessionName, const std::string& question)
	{
		AgentHandoffInput input;
		input.heading = "Context from RedSquirrel";
		// The question the person asked goes with the items: an agent that gets only context has nothing to answer.
		input.task = (question.empty() ? std::string("use the items below as the context for the next request.") : "answer this question from the items below: " + question)
			+ " Use only what the items show: an item without a code block is a summary from the index, so do not guess its code."
			" End with \"Gaps:\" and what was missing, or \"none\".";
		input.session = (sessionName != "Global" ? sessionName : std::string());
		for (const auto& item : items)
			input.items.push_back({ item.first, item.second });
		const std::string markdown = AgentHandoffMarkdown(input);
		SetClipboard(markdown);
		WorkState::Instance().RememberPrompt("agent", markdown);
		Shared().lastKind = "context";
		return markdown;
	}

	Json AgentCopyStateJson()
	{
		const std::string& last = Shared().ledger.Last();
		Json state = Json::object();
		if (!last.empty())
			state["agent_copy_last"] = last;   // waiting, ok, or failed:<reason>
		const Json card = AgentCardStateJson();   // agent_card_*: the Agent card on show
		for (const auto& [name, value] : card.items())
			state[name] = value;
		return state;
	}

	std::string AgentCopyLastKind()
	{
		return Shared().lastKind;
	}

	const AgentCopySlot& AgentCopySlotFor(const std::string& cacheId, bool large, bool goalTest, const std::function<Json()>& arguments, const AgentCopyExtras& extras)
	{
		return SlotFor(cacheId, large, goalTest, arguments, extras);
	}

	void AgentCopyPutText(const AgentCopySlot& slot, const std::string& markdown, const std::string& pageRequest)
	{
		Slot copy = slot;
		copy.markdown = markdown;
		Put(copy, copy.kind.empty() ? std::string("button") : copy.kind, 0, pageRequest);
	}

	std::string AgentCopySaveShared(const AgentCopySlot& slot, const std::string& markdown, const std::string& pageRequest, const std::string& name)
	{
		std::string safe;
		for (const char letter : name)
			safe += ((std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '-' || letter == '_' || letter == '.') ? letter : '_');
		const std::filesystem::path file = DefaultDataFolder() / "Share" / ((safe.empty() ? std::string("packet") : safe) + ".md");
		const std::string text = ClipboardText(markdown, pageRequest);
		SubmitOptions options;
		options.lane = TaskLane::Interactive;
		TaskHub::Instance().Submit("Save packet", TaskKind::Export, [file, text](TaskContext&)
		{
			std::error_code error;
			std::filesystem::create_directories(file.parent_path(), error);
			std::ofstream(file, std::ios::binary) << text;
		}, options);
		SetClipboard(ToUtf8(file));
		Shared().lastKind = slot.kind.empty() ? std::string("shared_folder") : slot.kind;
		return ToUtf8(file);
	}

	bool CopyToAgentButton(const RedSquirrelTheme& theme, const char* id, const std::string& cacheId, const std::function<Json()>& arguments, bool compact, const AgentCopyExtras& extras)
	{
		State& state = Shared();
		bool copied = false;
		ImGui::PushID(id);
		const ImGuiID buttonId = ImGui::GetID("##button");
		int depth = state.depths[buttonId];
		int goal = state.goals[buttonId];
		const auto goalSuffix = [&] { return std::string(goal == 1 ? "|test" : ""); };
		const auto slotFor = [&](int which) -> Slot& { return SlotFor(cacheId, which == 1, goal == 1, arguments, extras); };

		const Slot* known = nullptr;
		{
			const auto found = state.slots.find(cacheId + "|" + (depth == 1 ? "large" : "small") + goalSuffix());
			known = found == state.slots.end() ? nullptr : &found->second;
		}
		const bool justCopied = (state.copiedAt.count(buttonId) != 0 && ImGui::GetTime() - state.copiedAt[buttonId] < 2.5);
		const std::string label = compact ? std::string(justCopied ? ICON_FA_CHECK "##copyToAgent" : ICON_FA_CLIPBOARD "##copyToAgent")
			: std::string(ICON_FA_CLIPBOARD "  Copy to agent") + (known != nullptr && known->ok ? "  " + TokenText(known->tokens) : std::string());
		// In the crisp look a state chip is a dot and words, which would hide this among the states: Copy to agent is the
		// page's main action there, so it is the one filled button.
		const bool clicked = compact ? IconOnlyButton(label.c_str(), ImVec2(ImGui::GetFrameHeight(), 0.0f))
			: theme.Crisp() ? PrimaryButton(theme, label.c_str()) : StatusChip(theme, label.c_str(), Token::Accent);
		const bool rightClicked = (compact && ImGui::IsItemClicked(ImGuiMouseButton_Right));
		if (ImGui::IsItemHovered())
		{
			const Slot& slot = slotFor(depth);
			if (justCopied)
				ImGui::SetTooltip("Copied");
			else if (slot.ok)
				ImGui::SetTooltip("Copies the %s context as Markdown for an external agent: %s, %d left out by the budget.\nNothing is sent from here; no keys or tokens.%s",
					depth == 1 ? "Large" : "Small", TokenText(slot.tokens).c_str(), static_cast<int>(slot.notIncluded.size()), compact ? "\nRight-click for size and goal." : "");
			else if (!slot.error.empty())
				ImGui::SetTooltip("Nothing to copy: %s", slot.error.c_str());
			else
				ImGui::SetTooltip("Copy to agent: counting the tokens ...");
		}
		if (compact && clicked && slotFor(depth).ok)
		{
			const Slot& ready = slotFor(depth);
			Put(ready, ready.kind.empty() ? std::string("button") : ready.kind, buttonId);
			copied = true;
		}
		else if (clicked || rightClicked)
			ImGui::OpenPopup("##copyToAgentPopover");
		const float width = theme.metrics.Scaled(420.0f);
		ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, 480.0f));
		if (ImGui::BeginPopup("##copyToAgentPopover"))
		{
			if (arguments().value("kind", std::string()) == "pr")
			{
				static const char* const goals[] = { "Review", "Test" };
				if (SegmentedControl(theme, "##agentGoal", goals, 2, &goal))
					state.goals[buttonId] = goal;
				TextDisabledWrapped(goal == 1 ? "Goal: Test. The tests that reach the change, the changed functions no test reaches, and suggested test cases." : "Goal: Review. The change against its story and the team's rules.");
			}
			static const char* const sizes[] = { "Small", "Large" };
			if (SegmentedControl(theme, "##agentDepth", sizes, 2, &depth))
				state.depths[buttonId] = depth;
			const Slot& small = slotFor(0);
			const Slot& large = slotFor(1);
			const Slot& slot = depth == 1 ? large : small;
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			if (slot.ok)
				TextDisabledWrapped("%s", TokenText(slot.tokens).c_str());
			else if (!slot.error.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", slot.error.c_str());
			else if (theme.Crisp())
				Skeleton(theme, theme.metrics.Scaled(72.0f));   // still counting: a placeholder where the number will be
			else
				TextDisabledWrapped("counting ...");
			TextDisabledWrapped(depth == 1 ? "Large: the essentials plus the code around them: callers, callee bodies, types, tests, commits, whole functions."
				: "Small: the essentials only. Large adds the code around them.");
			if (slot.ok)
			{
				ImGui::Spacing();
				ImGui::TextUnformatted(slot.notIncluded.empty() ? "Not included (budget): nothing" : "Not included (budget)");
				for (std::size_t line = 0; line < slot.notIncluded.size() && line < 5; ++line)
					TextDisabledWrapped("- %s", slot.notIncluded[line].c_str());
				if (slot.notIncluded.size() > 5)
					TextDisabledWrapped("- and %zu more", slot.notIncluded.size() - 5);
			}
			ImGui::Spacing();
			bool askPage = false;
			std::string pageRequest;
			if (extras.pageRequest)
			{
				askPage = RedSquirrelCapabilities::Setting("brief_asks_page") != "off";
				if (SwitchRow(theme, "##askPage", "Ask the agent for an Atlas page",
						askPage ? "The brief asks for the answer as one Markdown page. Import page then opens that answer in the Atlas."
								: "A plain brief: the task and what RedSquirrel found.", &askPage))
					RedSquirrelCapabilities::SetSetting("brief_asks_page", askPage ? "on" : "off");
				if (askPage)
					pageRequest = extras.pageRequest();
				ImGui::Spacing();
			}
			ImGui::BeginDisabled(!slot.ok);
			if (MotionButton(ICON_FA_COPY "  Copy now"))
			{
				Put(slot, slot.kind.empty() ? std::string("button") : slot.kind, buttonId, pageRequest);   // the kind the script checks with AgentCopyLastKind
				copied = true;
				ImGui::CloseCurrentPopup();
			}
			if (!extras.saveName.empty())
			{
				ImGui::SameLine();
				if (MotionButton(ICON_FA_FLOPPY_DISK "  Save .md"))
				{
					const std::filesystem::path file = DefaultDataFolder() / "Share" / (extras.saveName + ".md");
					std::error_code error;
					std::filesystem::create_directories(file.parent_path(), error);
					std::ofstream(file, std::ios::binary) << ClipboardText(slot.markdown, pageRequest);
					SetClipboard(ToUtf8(file));
					state.copiedAt[buttonId] = ImGui::GetTime();
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Saves it under RedSquirrel's Share folder and copies the file's path");
			}
			ImGui::EndDisabled();
			ImGui::EndPopup();
		}
		if (!theme.Crisp() && !compact && state.copiedAt.count(buttonId) != 0 && ImGui::GetTime() - state.copiedAt[buttonId] < 2.5)
		{
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), ICON_FA_CHECK "  Copied");
		}
		if (!compact && AgentSendHasCopy())
		{
			ImGui::SameLine();
			AgentSendChip(theme);
		}
		// The crisp look confirms every copy, the icon-only buttons too, with a toast over the window.
		if (theme.Crisp())
			if (const auto when = state.copiedAt.find(buttonId); when != state.copiedAt.end())
				Toast(theme, "Copied to the clipboard", static_cast<float>(ImGui::GetTime() - when->second));
		ImGui::PopID();
		return copied;
	}

	// The page header with Copy to agent (Small | Large) at its right end: the pull request prompt of this branch, offline.
	void PageHeaderWithAgentCopy(const RedSquirrelTheme& theme, const char* icon, const char* title, const char* oneLine, bool canCopy, const std::string& cacheId, const std::string& branch,
		const std::string& notes)
	{
		const ImVec2 top = ImGui::GetCursorScreenPos();
		const float available = ImGui::GetContentRegionAvail().x;
		PageHeader(theme, icon, title, oneLine);
		if (!canCopy)
			return;
		const ImVec2 after = ImGui::GetCursorScreenPos();
		const float width = ImGui::CalcTextSize(ICON_FA_CLIPBOARD "  Copy to agent  \xE2\x89\x88 99.9K tokens").x + theme.metrics.Scaled(28.0f)
			+ (AgentSendHasCopy() ? ImGui::CalcTextSize(ICON_FA_SHARE "  Send to").x + theme.metrics.Scaled(40.0f) : 0.0f);
		ImGui::SetCursorScreenPos(ImVec2(top.x + (std::max)(available - width, 0.0f), top.y));
		CopyToAgentButton(theme, "##headerAgent", cacheId, [branch, notes] { return Json{ { "kind", "pr" }, { "key", branch }, { "notes", notes } }; });
		ImGui::SetCursorScreenPos(after);
	}
}

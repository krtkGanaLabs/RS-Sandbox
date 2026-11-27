#include "GUI_RedSquirrelAgentSend.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelAgentExecutor.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		struct SendState
		{
			AgentSendCopy copy;
			bool hasCopy = false;
			std::string copyId;        // from the clipboard text's own "Content id:" line
			AgentPacket packet;        // rebuilt from the copy, the way the executors get it
			bool hasPacket = false;
			bool useStub = false;
			int selected = 0;          // 0 Local, 1 API, 2 MCP
			int tab = 0;               // 0 Findings, 1 Journal
			StubExecutor stub;
			LocalExecutor local;
			ApiExecutor api;
			McpStdioExecutor mcp;
			bool runnersSet = false;
			JobHandle job;
			std::string sentId;        // content id of the packet that was sent
			std::string sentKind;
		};

		SendState& Shared()
		{
			static SendState state;
			return state;
		}

		void EnsureRunners(SendState& state)
		{
			if (state.runnersSet)
				return;
			const AgentWorkRunner runner = MakeTaskHubRunner(TaskHub::Instance());   // events come from the Background lane
			state.stub.SetRunner(runner);
			state.local.SetRunner(runner);
			state.api.SetRunner(runner);
			state.mcp.SetRunner(runner);
			state.runnersSet = true;
		}

		Executor& Pick(SendState& state, int which)
		{
			if (which == 1)
				return state.api;
			if (which == 2)
				return state.mcp;
			return (state.useStub ? static_cast<Executor&>(state.stub) : static_cast<Executor&>(state.local));
		}

		void Refresh(SendState& state)
		{
			state.api.SetEnabled(RedSquirrelCapabilities::Setting("agent_api") == "on");
		}

		const char* RowLabel(int which)
		{
			return (which == 0 ? ICON_FA_DESKTOP "  Send to Local" : which == 1 ? ICON_FA_CLOUD "  Send to API" : ICON_FA_PLUG "  Send to MCP");
		}

		std::string Where(const AgentResultFinding& finding)
		{
			return (finding.path + (finding.line > 0 ? ":" + std::to_string(finding.line) : std::string()));
		}

		void DrawJob(const RedSquirrelTheme& theme, SendState& state)
		{
			const JobHandle& job = state.job;
			ImGui::Separator();
			ImGui::AlignTextToFramePadding();
			ImGui::Text("Job on %s: %s", job.Executor().c_str(), JobStatusName(job.Status()));
			if (job.Status() == JobStatus::Running)
			{
				ImGui::SameLine();
				if (MotionButton(ICON_FA_STOP "  Stop"))
					job.Stop();
				if (state.selected == 2)
					TextDisabledWrapped("%s", McpStdioExecutor::kWaiting);
			}
			if (job.Status() == JobStatus::Failed)
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", job.Error().c_str());
			static const char* const tabs[] = { "Findings", "Journal" };
			for (int which = 0; which < 2; ++which)
			{
				if (which > 0)
					ImGui::SameLine();
				const bool active = (state.tab == which);
				if (active)
					ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Accent)));
				if (MotionButton(tabs[which]))
					state.tab = which;
				if (active)
					ImGui::PopStyleColor();
			}
			if (state.tab == 0)
			{
				const std::vector<AgentResultFinding> findings = job.Findings();
				if (findings.empty())
					TextDisabledWrapped("No findings yet.");
				for (const AgentResultFinding& finding : findings)
				{
					ImGui::TextUnformatted(finding.text.c_str());
					TextDisabledWrapped("%s  %s  %s", Where(finding).c_str(), finding.check.c_str(), finding.severity.c_str());
				}
				const std::vector<AgentResultCommit> commits = job.Commits();
				for (const AgentResultCommit& commit : commits)
					TextDisabledWrapped("%s  %s", commit.sha.c_str(), commit.subject.c_str());
			}
			else
			{
				const std::vector<AgentResultStep> journal = job.Journal();
				if (journal.empty())
					TextDisabledWrapped("No steps yet.");
				for (const AgentResultStep& step : journal)
					ImGui::Text("Step %d  %s  (%s, %d tokens)", step.step, step.note.c_str(), step.state.c_str(), step.tokens);
			}
		}
	}

	AgentSendPrepared AgentSendPrepare(const AgentSendCopy& copy)
	{
		AgentSendPrepared prepared;
		prepared.copy = copy;
		prepared.hasPacket = RebuildAgentPacketFromCopy(copy.markdown, copy.title, copy.kind, copy.depth, copy.tokens, copy.notIncluded, copy.origin, copy.notes,
			prepared.packet, prepared.copyId);
		return prepared;
	}

	void AgentSendAdopt(AgentSendPrepared&& prepared)
	{
		SendState& state = Shared();
		state.copy = std::move(prepared.copy);
		state.hasCopy = true;
		state.hasPacket = prepared.hasPacket;
		state.copyId = prepared.hasPacket ? std::move(prepared.copyId) : std::string();
		if (prepared.hasPacket)
			state.packet = std::move(prepared.packet);
	}

	void AgentSendNoteCopy(const AgentSendCopy& copy)
	{
		AgentSendAdopt(AgentSendPrepare(copy));
	}

	bool AgentSendHasCopy()
	{
		return Shared().hasCopy;
	}

	void AgentSendShowJob(const JobHandle& job, const AgentPacket& packet)
	{
		SendState& state = Shared();
		state.job = job;
		state.sentId = packet.contentId;
		state.sentKind = AgentJobKindName(packet.jobKind);
		state.tab = 1;   // the journal: steps in order
	}

	void AgentSendUseStubExecutor()
	{
		Shared().useStub = true;
	}

	void AgentSendChip(const RedSquirrelTheme& theme)
	{
		SendState& state = Shared();
		if (!state.hasCopy)
			return;
		EnsureRunners(state);
		Refresh(state);
		if (StatusChip(theme, ICON_FA_SHARE "  Send to", Token::Accent))
			ImGui::OpenPopup("##sendToPopover");
		const float width = theme.metrics.Scaled(480.0f);
		// The chip may sit low on the screen (the card docked at the bottom): the popover keeps to the room under it and scrolls.
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const float below = viewport->WorkPos.y + viewport->WorkSize.y - ImGui::GetItemRectMax().y - theme.metrics.Scaled(8.0f);
		const float tallest = (std::max)(theme.metrics.Scaled(240.0f), (std::min)(theme.metrics.Scaled(560.0f), below));
		ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, tallest));
		if (!ImGui::BeginPopup("##sendToPopover"))
			return;
		ImGui::AlignTextToFramePadding();
		if (state.hasPacket)
		{
			ImGui::Text("Packet v%d", state.packet.version);
			ImGui::SameLine();
			TextDisabledWrapped("%s  Content id: %s", AgentJobKindName(state.packet.jobKind), state.packet.contentId.c_str());
		}
		else
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "This copy has no content id, so there is no packet to send.");
		TextDisabledWrapped("The packet is the text you copied, in one versioned form. Nothing is pushed, nothing is written to Azure DevOps.");
		ImGui::Spacing();
		const float rowWidth = ImGui::GetContentRegionAvail().x;
		for (int which = 0; which < 3; ++which)
		{
			Executor& executor = Pick(state, which);
			const ExecutorState executorState = executor.State();
			const bool off = (executorState.kind == ExecutorStateKind::Off);
			const bool chosen = (state.selected == which);
			if (chosen)
				ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Accent)));
			ImGui::BeginDisabled(off);
			if (MotionButton(RowLabel(which), ImVec2(rowWidth * 0.55f, 0.0f)))
				state.selected = which;
			ImGui::EndDisabled();
			if (off && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", executorState.reason.c_str());
			if (chosen)
				ImGui::PopStyleColor();
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			if (executorState.kind == ExecutorStateKind::Ready)
				ImGui::TextUnformatted("Ready");
			else if (executorState.kind == ExecutorStateKind::Waiting)
				ImGui::TextUnformatted(executorState.reason.c_str());
			else
				ImGui::TextUnformatted("Off");
		}
		TextDisabledWrapped("MCP is stdio only, no port (address check: %s)", state.mcp.BindLabel().c_str());
		ImGui::Spacing();
		Executor& chosen = Pick(state, state.selected);
		const bool running = (state.job.Valid() && state.job.Status() == JobStatus::Running);
		ImGui::BeginDisabled(!state.hasPacket || running || chosen.State().kind == ExecutorStateKind::Off);
		if (MotionButton(ICON_FA_PAPER_PLANE "  Send"))
		{
			state.sentId = state.packet.contentId;
			state.sentKind = AgentJobKindName(state.packet.jobKind);
			state.job = chosen.Submit(state.packet, nullptr);
			state.tab = 0;
		}
		ImGui::EndDisabled();
		if (state.job.Valid())
			DrawJob(theme, state);
		ImGui::EndPopup();
	}

	Json AgentSendStateJson()
	{
		SendState& state = Shared();
		Refresh(state);
		static const char* const names[] = { "local", "api", "mcp" };
		Json json = { { "agent_network", "no" }, { "agent_pushed", "no" }, { "agent_ado", "no" } };
		for (int which = 0; which < 3; ++which)
			json[std::string("agent_exec_") + names[which]] = ExecutorStateName(Pick(state, which).State().kind);
		json["agent_exec_api_reason"] = state.api.State().reason;
		json["agent_mcp_bind"] = state.mcp.Bind();
		const std::string& copyId = state.copyId;   // cached when the copy was adopted; never re-split per state read
		json["agent_copy_content_id"] = (!copyId.empty() ? copyId : std::string("none"));
		json["agent_packet_content_id"] = (state.hasPacket ? state.packet.contentId : std::string("none"));
		json["agent_packet_ids_match"] = (state.hasPacket && state.packet.contentId == copyId) ? "yes" : "no";
		if (state.hasPacket)
		{
			json["agent_packet_version"] = state.packet.version;
			json["agent_packet_kind"] = AgentJobKindName(state.packet.jobKind);
		}
		if (state.job.Valid())
		{
			json["agent_job_executor"] = state.job.Executor();
			json["agent_job_status"] = JobStatusName(state.job.Status());
			json["agent_job_findings"] = state.job.Findings().size();
			json["agent_job_journal"] = state.job.Journal().size();
			json["agent_job_commits"] = state.job.Commits().size();
			json["agent_job_ids_match"] = (state.job.PacketContentId() == state.sentId && state.sentId == state.packet.contentId) ? "yes" : "no";
			AgentResult read;
			std::string error;
			const bool over = (state.job.Status() != JobStatus::Running);
			json["agent_job_result_valid"] = (over && ParseAgentResult(AgentResultToJson(state.job.Result()).dump(), state.sentId,
				state.sentKind == "task" ? AgentJobKind::Task : AgentJobKind::Review, read, error)) ? "yes" : "no";
		}
		return json;
	}
}

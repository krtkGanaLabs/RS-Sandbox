#include "DreyFeed.h"
#include "DreyPolicy.h"

#include <utility>

namespace redsquirrel::drey
{
    namespace
    {
        constexpr float CardPadding  = 10.0f;
        constexpr float CardRounding = 8.0f;
        constexpr float CardSpacing  = 8.0f;
    }

    DreyFeed::DreyFeed(DreyHost host)
        : m_host(std::move(host))
    {
    }

    void DreyFeed::Inject(DreyCardContent content)
    {
        if (content.html.size() > MaxHtmlBytes)
        {
            content.html = "<p>This page is larger than " + std::to_string(MaxHtmlBytes / (1024 * 1024)) +
                           " MB and was not shown.</p>";
        }
        if (content.title.empty())
        {
            content.title = "Page";
        }

        const std::scoped_lock lock(m_pendingMutex);
        m_pending.push_back(std::move(content));
    }

    bool DreyFeed::InjectFile(const std::filesystem::path& file, const std::string& source)
    {
        const auto allowed = ResolveLocalResource(file.generic_string(), {}, m_host.resourceRoot);
        const auto html    = allowed ? ReadLocalText(*allowed, MaxHtmlBytes) : std::nullopt;
        if (!html)
        {
            return false;
        }
        DreyCardContent content;
        content.title      = allowed->filename().string();
        content.html       = *html;
        content.source     = source;
        content.baseFolder = allowed->parent_path();
        Inject(std::move(content));
        return true;
    }

    void DreyFeed::TakePending()
    {
        std::vector<DreyCardContent> arrived;
        {
            const std::scoped_lock lock(m_pendingMutex);
            arrived.swap(m_pending);
        }

        const std::string themeCss = ThemeCssFromImGui();
        if (themeCss != m_themeCss)
        {
            m_themeCss = themeCss;
            for (auto& card : m_cards)
            {
                card->Restyle(m_themeCss);
            }
        }

        for (auto& content : arrived)
        {
            m_cards.push_back(std::make_unique<DreyCard>(m_host, std::move(content), m_themeCss));
        }
        if (m_cards.size() > MaxCards)
        {
            m_cards.erase(m_cards.begin(), m_cards.begin() + static_cast<std::ptrdiff_t>(m_cards.size() - MaxCards));
        }
    }

    void DreyFeed::Draw(const char* id)
    {
        TakePending();

        ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_None);
        if (m_cards.empty())
        {
            ImGui::TextDisabled("Pages from a model or a report show up here.");
        }

        const float  width        = ImGui::GetContentRegionAvail().x;
        std::size_t  removeIndex  = m_cards.size();
        for (std::size_t index = 0; index < m_cards.size(); ++index)
        {
            bool removeRequested = false;
            DrawCard(index, width, removeRequested);
            if (removeRequested)
            {
                removeIndex = index;
            }
        }
        if (removeIndex < m_cards.size())
        {
            m_cards.erase(m_cards.begin() + static_cast<std::ptrdiff_t>(removeIndex));
        }
        ImGui::EndChild();
    }

    void DreyFeed::DrawCard(std::size_t index, float width, bool& removeRequested)
    {
        DreyCard&   card     = *m_cards[index];
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const float innerWidth = std::max(1.0f, width - 2.0f * CardPadding);

        ImGui::PushID(static_cast<int>(index));
        drawList->ChannelsSplit(2);
        drawList->ChannelsSetCurrent(1);

        const ImVec2 cardTop = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(cardTop.x + CardPadding, cardTop.y + CardPadding));
        ImGui::BeginGroup();

        // Title row: title, source, refused-resource hint, close.
        ImGui::TextUnformatted(card.Title().c_str());
        if (!card.Source().empty())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", card.Source().c_str());
        }
        if (card.RefusedResources() > 0)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("(%d blocked)", card.RefusedResources());
            ImGui::SetItemTooltip("Only files inside the workspace folder are loaded; nothing from the network.");
        }
        const float copyWidth  = ImGui::CalcTextSize("Copy").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        const float closeWidth = ImGui::GetFrameHeight();
        ImGui::SameLine(innerWidth - closeWidth - copyWidth - ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::SmallButton("Copy"))
        {
            ImGui::SetClipboardText(card.PlainText().c_str());
        }
        ImGui::SetItemTooltip("Copy this page's text");
        ImGui::SameLine();
        if (ImGui::SmallButton("x"))
        {
            removeRequested = true;
        }
        ImGui::SetItemTooltip("Remove this card");

        card.Draw("page", innerWidth);
        ImGui::EndGroup();

        const ImVec2 cardBottom(cardTop.x + width, ImGui::GetItemRectMax().y + CardPadding);
        drawList->ChannelsSetCurrent(0);
        drawList->AddRectFilled(cardTop, cardBottom, ImGui::GetColorU32(ImGuiCol_FrameBg), CardRounding);
        drawList->AddRect(cardTop, cardBottom, ImGui::GetColorU32(ImGuiCol_Border), CardRounding);
        drawList->ChannelsMerge();

        ImGui::SetCursorScreenPos(ImVec2(cardTop.x, cardBottom.y));
        ImGui::Dummy(ImVec2(width, CardSpacing));
        ImGui::PopID();
    }
}

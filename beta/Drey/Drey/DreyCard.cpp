#include "DreyCard.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace redsquirrel::drey
{
    namespace
    {
        std::string CssColor(ImGuiCol colorIndex)
        {
            const ImVec4 color = ImGui::GetStyleColorVec4(colorIndex);
            char         text[32];
            std::snprintf(text, sizeof(text), "#%02x%02x%02x", static_cast<int>(color.x * 255.0f + 0.5f),
                          static_cast<int>(color.y * 255.0f + 0.5f), static_cast<int>(color.z * 255.0f + 0.5f));
            return text;
        }

        void IgnoreRedraw(const litehtml::position&) {}

        std::size_t FindIgnoringCase(const std::string& text, const std::string& needle, std::size_t from)
        {
            const auto found = std::search(text.begin() + static_cast<std::ptrdiff_t>(std::min(from, text.size())), text.end(),
                                           needle.begin(), needle.end(), [](char left, char right) {
                                               return std::tolower(static_cast<unsigned char>(left)) ==
                                                      std::tolower(static_cast<unsigned char>(right));
                                           });
            return (found == text.end() ? std::string::npos : static_cast<std::size_t>(found - text.begin()));
        }
    }

    std::string LiftInlineSvgs(const std::string& html, std::vector<std::shared_ptr<DreySvg>>& pictures)
    {
        std::string result;
        std::size_t position = 0;
        while (true)
        {
            const std::size_t start = FindIgnoringCase(html, "<svg", position);
            if (start == std::string::npos)
            {
                break;
            }
            const std::size_t close = FindIgnoringCase(html, "</svg>", start);
            if (close == std::string::npos)
            {
                break; // unclosed: litehtml ignores the rest anyway
            }
            const std::size_t end = close + 6;
            result.append(html, position, start - position);

            std::shared_ptr<DreySvg> picture(DreySvg::Parse(html.substr(start, end - start)));
            if (picture)
            {
                result += "<img src=\"drey-svg:" + std::to_string(pictures.size()) + "\" style=\"max-width:100%\">";
                pictures.push_back(std::move(picture));
            }
            position = end;
        }
        result.append(html, position, std::string::npos);
        return result;
    }

    std::string ThemeCssFromImGui()
    {
        const std::string text      = CssColor(ImGuiCol_Text);
        const std::string muted     = CssColor(ImGuiCol_TextDisabled);
        const std::string link      = CssColor(ImGuiCol_TextLink);
        const std::string codeFill  = CssColor(ImGuiCol_FrameBg);
        const std::string lineColor = CssColor(ImGuiCol_Separator);

        return "html, body { color: " + text + "; background: transparent; margin: 0; }\n"
               "a { color: " + link + "; }\n"
               "code, pre { font-family: monospace; background: " + codeFill + "; }\n"
               "pre { padding: 6px; }\n"
               "hr { border: 0; border-top: 1px solid " + lineColor + "; }\n"
               "th, td { border: 1px solid " + lineColor + "; padding: 2px 6px; }\n"
               "table { border-collapse: collapse; }\n"
               "blockquote, figcaption, small { color: " + muted + "; }\n";
    }

    DreyCard::DreyCard(const DreyHost& host, DreyCardContent content, const std::string& themeCss)
        : m_host(host)
        , m_content(std::move(content))
        , m_container(host, m_content.baseFolder)
    {
        Build(themeCss);
    }

    void DreyCard::Build(const std::string& themeCss)
    {
        m_inlineSvgs.clear();
        const std::string html = LiftInlineSvgs(m_content.html, m_inlineSvgs);
        m_container.SetInlineSvgs(m_inlineSvgs);
        m_document     = litehtml::document::createFromString(html.c_str(), &m_container,
                                                              litehtml::master_css, themeCss);
        m_laidOutWidth = -1.0f;
        m_height       = 0.0f;
    }

    void DreyCard::Restyle(const std::string& themeCss)
    {
        Build(themeCss);
    }

    std::string DreyCard::PlainText() const
    {
        std::string text;
        if (m_document && m_document->root())
        {
            m_document->root()->get_text(text);
        }
        // litehtml keeps the source's line breaks and runs of spaces; tidy them into single spaces and lines.
        std::string tidy;
        bool        pendingSpace = false;
        for (const char letter : text)
        {
            if (letter == ' ' || letter == '\t' || letter == '\r' || letter == '\n')
            {
                pendingSpace = !tidy.empty();
                continue;
            }
            if (pendingSpace)
            {
                tidy += ' ';
                pendingSpace = false;
            }
            tidy += letter;
        }
        for (const auto& picture : m_inlineSvgs)
        {
            const std::string words = picture->Text();
            if (!words.empty())
            {
                tidy += "\n\n[picture]\n" + words;
            }
        }
        return tidy;
    }

    float DreyCard::LayoutHeight(float width)
    {
        const float layoutWidth = std::max(1.0f, std::floor(width));
        if (!m_document)
        {
            return 0.0f;
        }
        if (layoutWidth != m_laidOutWidth)
        {
            m_container.SetLayoutWidth(layoutWidth);
            m_document->render(layoutWidth);
            m_laidOutWidth = layoutWidth;
            m_height       = std::ceil(static_cast<float>(m_document->height()));
        }
        return m_height;
    }

    void DreyCard::Draw(const char* id, float width)
    {
        const float  height = std::max(1.0f, LayoutHeight(width));
        const ImVec2 origin = ImGui::GetCursorScreenPos();

        ImGui::InvisibleButton(id, ImVec2(std::max(1.0f, width), height));
        if (!m_document || !ImGui::IsItemVisible())
        {
            return;
        }

        // Mouse first, so hover colours show in this frame.
        const ImVec2 mouse   = ImGui::GetIO().MousePos;
        const float  localX  = mouse.x - origin.x;
        const float  localY  = mouse.y - origin.y;
        const bool   hovered = ImGui::IsItemHovered();
        if (hovered)
        {
            m_document->on_mouse_over(localX, localY, localX, localY, IgnoreRedraw);
            if (ImGui::IsItemActivated())
            {
                m_document->on_lbutton_down(localX, localY, localX, localY, IgnoreRedraw);
            }
            if (ImGui::IsItemDeactivated())
            {
                m_document->on_lbutton_up(localX, localY, localX, localY, IgnoreRedraw);
            }
            if (m_container.WantsHandCursor())
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            }
        }
        else
        {
            if (ImGui::IsItemDeactivated())
            {
                m_document->on_button_cancel(IgnoreRedraw); // pressed here, released elsewhere
            }
            if (m_wasHovered)
            {
                m_document->on_mouse_leave(IgnoreRedraw);
            }
        }
        m_wasHovered = hovered;

        if (auto clicked = m_container.TakeClickedLink(); clicked && m_host.openLink)
        {
            m_host.openLink(*clicked);
        }

        ImDrawList*      drawList = ImGui::GetWindowDrawList();
        const ImVec2     clipMin  = drawList->GetClipRectMin();
        const ImVec2     clipMax  = drawList->GetClipRectMax();
        litehtml::position visible(clipMin.x, clipMin.y, clipMax.x - clipMin.x, clipMax.y - clipMin.y);

        m_container.SetActiveDrawList(drawList);
        m_document->draw(reinterpret_cast<litehtml::uint_ptr>(drawList), origin.x, origin.y, &visible);
        m_container.SetActiveDrawList(nullptr);
    }
}

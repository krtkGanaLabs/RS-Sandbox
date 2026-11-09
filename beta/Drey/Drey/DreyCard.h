#pragma once

// Drey: one HTML page drawn as a card. UI thread only.

#include "DreyContainer.h"

#include <memory>
#include <string>

namespace redsquirrel::drey
{
    // What a model, a command or a file hands over.
    struct DreyCardContent
    {
        std::string           title;
        std::string           html;
        std::string           source;     // who sent it ("agent", "rs report", a file name); shown on the card
        std::filesystem::path baseFolder; // relative links resolve here (inside the host's resource root)
    };

    class DreyCard
    {
    public:
        DreyCard(const DreyHost& host, DreyCardContent content, const std::string& themeCss);

        DreyCard(const DreyCard&)            = delete;
        DreyCard& operator=(const DreyCard&) = delete;

        // Lays the page out for this width (only when the width changed) and returns its height.
        float LayoutHeight(float width);

        // Draws the page at the cursor as one ImGui item and handles hover and clicks.
        void Draw(const char* id, float width);

        // Rebuilds the page with new theme colours (dark/light switch).
        void Restyle(const std::string& themeCss);

        const std::string& Title() const { return m_content.title; }
        const std::string& Source() const { return m_content.source; }
        const std::string& Html() const { return m_content.html; }
        int                RefusedResources() const { return m_container.RefusedResources(); }

        // The page's words (and its pictures' labels), for Copy text.
        std::string PlainText() const;

    private:
        void Build(const std::string& themeCss);

        const DreyHost&           m_host;
        DreyCardContent           m_content;
        DreyContainer             m_container;
        litehtml::document::ptr   m_document;
        std::vector<std::shared_ptr<DreySvg>> m_inlineSvgs;
        float                     m_laidOutWidth = -1.0f;
        float                     m_height       = 0.0f;
        bool                      m_wasHovered   = false;
    };

    // Moves each inline <svg>...</svg> out of the HTML into `pictures` and leaves <img src="drey-svg:N"> in its place.
    // An SVG that does not parse is dropped. Exposed for tests.
    std::string LiftInlineSvgs(const std::string& html, std::vector<std::shared_ptr<DreySvg>>& pictures);

    // CSS that makes a page follow the current ImGui colours and font size.
    std::string ThemeCssFromImGui();
}

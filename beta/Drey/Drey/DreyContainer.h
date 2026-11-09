#pragma once

// Drey: litehtml's drawing callbacks on an ImDrawList. One container per card, UI thread only.

#include "DreyHost.h"
#include "DreySvg.h"

#include <litehtml.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace redsquirrel::drey
{
    class DreyContainer final : public litehtml::document_container
    {
    public:
        DreyContainer(const DreyHost& host, std::filesystem::path baseFolder);

        void SetLayoutWidth(float width) { m_layoutWidth = width; }
        void SetActiveDrawList(ImDrawList* drawList) { m_activeDrawList = drawList; }

        // The link clicked since the last call, if any.
        std::optional<std::string> TakeClickedLink();

        // Inline <svg> blocks of the page, addressed as "drey-svg:<index>" (DreyCard sets them before parsing).
        void SetInlineSvgs(std::vector<std::shared_ptr<DreySvg>> pictures) { m_inlineSvgs = std::move(pictures); }

        // How many images the policy refused (shown as a hint on the card).
        int RefusedResources() const { return m_refusedResources; }

        // litehtml::document_container
        litehtml::uint_ptr create_font(const litehtml::font_description& description, const litehtml::document* document,
                                       litehtml::font_metrics* metrics) override;
        void               delete_font(litehtml::uint_ptr fontHandle) override;
        litehtml::pixel_t  text_width(const char* text, litehtml::uint_ptr fontHandle) override;
        void               draw_text(litehtml::uint_ptr drawContext, const char* text, litehtml::uint_ptr fontHandle,
                                     litehtml::web_color color, const litehtml::position& position) override;
        litehtml::pixel_t  pt_to_px(float points) const override;
        litehtml::pixel_t  get_default_font_size() const override;
        const char*        get_default_font_name() const override;
        void draw_list_marker(litehtml::uint_ptr drawContext, const litehtml::list_marker& marker) override;
        void load_image(const char* src, const char* baseUrl, bool redrawOnReady) override;
        void get_image_size(const char* src, const char* baseUrl, litehtml::size& size) override;
        void draw_image(litehtml::uint_ptr drawContext, const litehtml::background_layer& layer, const std::string& url,
                        const std::string& baseUrl) override;
        void draw_solid_fill(litehtml::uint_ptr drawContext, const litehtml::background_layer& layer,
                             const litehtml::web_color& color) override;
        void draw_linear_gradient(litehtml::uint_ptr drawContext, const litehtml::background_layer& layer,
                                  const litehtml::background_layer::linear_gradient& gradient) override;
        void draw_radial_gradient(litehtml::uint_ptr drawContext, const litehtml::background_layer& layer,
                                  const litehtml::background_layer::radial_gradient& gradient) override;
        void draw_conic_gradient(litehtml::uint_ptr drawContext, const litehtml::background_layer& layer,
                                 const litehtml::background_layer::conic_gradient& gradient) override;
        void draw_borders(litehtml::uint_ptr drawContext, const litehtml::borders& borders,
                          const litehtml::position& drawPosition, bool root) override;
        void set_caption(const char*) override {}
        void set_base_url(const char*) override {}
        void link(const std::shared_ptr<litehtml::document>&, const litehtml::element::ptr&) override {}
        void on_anchor_click(const char* url, const litehtml::element::ptr& element) override;
        void on_mouse_event(const litehtml::element::ptr&, litehtml::mouse_event) override {}
        void set_cursor(const char* cursor) override;
        void transform_text(std::string& text, litehtml::text_transform transform) override;
        void import_css(std::string& text, const std::string& url, std::string& baseUrl) override;
        void set_clip(const litehtml::position& position, const litehtml::border_radiuses& radiuses) override;
        void del_clip() override;
        void get_viewport(litehtml::position& viewport) const override;
        litehtml::element::ptr create_element(const char*, const litehtml::string_map&,
                                              const std::shared_ptr<litehtml::document>&) override
        {
            return nullptr;
        }
        void get_media_features(litehtml::media_features& media) const override;
        void get_language(std::string& language, std::string& culture) const override;

        bool WantsHandCursor() const { return m_wantsHandCursor; }

    private:
        struct FontEntry
        {
            ImFont* font            = nullptr;
            float   size            = 0.0f;
            bool    fakeBold        = false;
            int     decorationLines = 0;
        };

        struct ImageEntry
        {
            std::optional<DreyImage> image; // empty: refused or failed
            std::shared_ptr<DreySvg> svg;   // an SVG drawn as shapes instead of a texture
        };

        ImFont*     PickFont(const litehtml::font_description& description, bool& fakeBold) const;
        ImageEntry& ImageFor(const char* src, const char* baseUrl);
        ImDrawList* DrawListFrom(litehtml::uint_ptr drawContext) const;

        const DreyHost&                          m_host;
        std::filesystem::path                    m_baseFolder;
        std::vector<std::unique_ptr<FontEntry>>  m_fonts;
        std::map<std::string, ImageEntry>        m_images;
        std::vector<std::shared_ptr<DreySvg>>    m_inlineSvgs;
        ImDrawList*                              m_activeDrawList = nullptr;
        int                                      m_clipDepth      = 0;
        float                                    m_layoutWidth    = 600.0f;
        int                                      m_refusedResources = 0;
        bool                                     m_wantsHandCursor  = false;
        std::optional<std::string>               m_clickedLink;
    };
}

#include "DreyContainer.h"
#include "DreyPolicy.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace redsquirrel::drey
{
    namespace
    {
        ImU32 ToImColor(const litehtml::web_color& color)
        {
            return IM_COL32(color.red, color.green, color.blue, color.alpha);
        }

        ImVec2 TopLeft(const litehtml::position& position)
        {
            return ImVec2(position.x, position.y);
        }

        ImVec2 BottomRight(const litehtml::position& position)
        {
            return ImVec2(position.x + position.width, position.y + position.height);
        }

        float CornerRounding(const litehtml::border_radiuses& radiuses)
        {
            // ImGui rounds all corners alike; the largest of the four reads closest to the page.
            return (std::max({ radiuses.top_left_x.value(), radiuses.top_right_x.value(),
                               radiuses.bottom_left_x.value(), radiuses.bottom_right_x.value() }));
        }

        bool IsMonospaceFamily(const std::string& family)
        {
            std::string lower(family);
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
            return lower.find("mono") != std::string::npos || lower.find("courier") != std::string::npos ||
                   lower.find("consolas") != std::string::npos;
        }

        bool IsVisible(const litehtml::border& border)
        {
            return border.width.value() > 0.0f && border.style != litehtml::border_style_none &&
                   border.style != litehtml::border_style_hidden && border.color.alpha > 0;
        }

        bool IsSvgFile(const std::filesystem::path& file)
        {
            std::string extension = file.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
            return extension == ".svg";
        }

        bool SameBorder(const litehtml::border& first, const litehtml::border& second)
        {
            return first.width == second.width && first.style == second.style && first.color == second.color;
        }
    }

    DreyContainer::DreyContainer(const DreyHost& host, std::filesystem::path baseFolder)
        : m_host(host)
        , m_baseFolder(std::move(baseFolder))
    {
    }

    std::optional<std::string> DreyContainer::TakeClickedLink()
    {
        std::optional<std::string> clicked;
        clicked.swap(m_clickedLink);
        return clicked;
    }

    ImDrawList* DreyContainer::DrawListFrom(litehtml::uint_ptr drawContext) const
    {
        return drawContext != 0 ? reinterpret_cast<ImDrawList*>(drawContext) : m_activeDrawList;
    }

    // ---- fonts ----------------------------------------------------------------------------------

    ImFont* DreyContainer::PickFont(const litehtml::font_description& description, bool& fakeBold) const
    {
        const DreyFonts& fonts    = m_host.fonts;
        ImFont*          regular  = fonts.regular ? fonts.regular : ImGui::GetFont();
        const bool       isBold   = description.weight >= 600;
        const bool       isItalic = description.style == litehtml::font_style_italic;

        fakeBold = false;
        if (IsMonospaceFamily(description.family) && fonts.monospace)
        {
            fakeBold = isBold;
            return fonts.monospace;
        }
        if (isBold && isItalic && fonts.boldItalic)
        {
            return fonts.boldItalic;
        }
        if (isBold && fonts.bold)
        {
            return fonts.bold;
        }
        if (isItalic && fonts.italic)
        {
            fakeBold = isBold;
            return fonts.italic;
        }
        fakeBold = isBold;
        return regular;
    }

    litehtml::uint_ptr DreyContainer::create_font(const litehtml::font_description& description,
                                                  const litehtml::document*, litehtml::font_metrics* metrics)
    {
        auto entry             = std::make_unique<FontEntry>();
        entry->font            = PickFont(description, entry->fakeBold);
        entry->size            = std::max(1.0f, std::round(description.size.value()));
        entry->decorationLines = description.decoration_line;

        if (metrics)
        {
            const ImFontBaked* baked = entry->font->GetFontBaked(entry->size);
            const float ascent  = baked ? baked->Ascent : entry->size * 0.8f;
            const float descent = baked ? -baked->Descent : entry->size * 0.2f;

            metrics->font_size   = entry->size;
            metrics->ascent      = ascent;
            metrics->descent     = descent;
            metrics->height      = ascent + descent;
            metrics->x_height    = entry->font->CalcTextSizeA(entry->size, FLT_MAX, 0.0f, "x").y * 0.5f;
            metrics->ch_width    = entry->font->CalcTextSizeA(entry->size, FLT_MAX, 0.0f, "0").x;
            metrics->draw_spaces = (entry->decorationLines != 0);
            metrics->sub_shift   = entry->size / 5.0f;
            metrics->super_shift = entry->size / 3.0f;
        }

        m_fonts.push_back(std::move(entry));
        return reinterpret_cast<litehtml::uint_ptr>(m_fonts.back().get());
    }

    void DreyContainer::delete_font(litehtml::uint_ptr fontHandle)
    {
        const auto* target = reinterpret_cast<const FontEntry*>(fontHandle);
        std::erase_if(m_fonts, [target](const std::unique_ptr<FontEntry>& entry) { return entry.get() == target; });
    }

    litehtml::pixel_t DreyContainer::text_width(const char* text, litehtml::uint_ptr fontHandle)
    {
        const auto* entry = reinterpret_cast<const FontEntry*>(fontHandle);
        const float width = entry->font->CalcTextSizeA(entry->size, FLT_MAX, 0.0f, text).x;
        return (entry->fakeBold ? width + 1.0f : width);
    }

    void DreyContainer::draw_text(litehtml::uint_ptr drawContext, const char* text, litehtml::uint_ptr fontHandle,
                                  litehtml::web_color color, const litehtml::position& position)
    {
        ImDrawList* drawList = DrawListFrom(drawContext);
        const auto* entry    = reinterpret_cast<const FontEntry*>(fontHandle);
        const ImU32 textColor = ToImColor(color);

        drawList->AddText(entry->font, entry->size, TopLeft(position), textColor, text);
        if (entry->fakeBold)
        {
            drawList->AddText(entry->font, entry->size, ImVec2(position.x + 1.0f, position.y), textColor, text);
        }

        const float left  = position.x;
        const float right = position.x + position.width;
        if (entry->decorationLines & litehtml::text_decoration_line_underline)
        {
            const float lineY = position.y + position.height - 1.0f;
            drawList->AddLine(ImVec2(left, lineY), ImVec2(right, lineY), textColor);
        }
        if (entry->decorationLines & litehtml::text_decoration_line_line_through)
        {
            const float lineY = position.y + position.height * 0.55f;
            drawList->AddLine(ImVec2(left, lineY), ImVec2(right, lineY), textColor);
        }
        if (entry->decorationLines & litehtml::text_decoration_line_overline)
        {
            drawList->AddLine(ImVec2(left, position.y), ImVec2(right, position.y), textColor);
        }
    }

    litehtml::pixel_t DreyContainer::pt_to_px(float points) const
    {
        return (points * 96.0f / 72.0f);
    }

    litehtml::pixel_t DreyContainer::get_default_font_size() const
    {
        return (m_host.defaultFontSize > 0.0f ? m_host.defaultFontSize : ImGui::GetFontSize());
    }

    const char* DreyContainer::get_default_font_name() const
    {
        return "sans-serif";
    }

    void DreyContainer::transform_text(std::string& text, litehtml::text_transform transform)
    {
        if (transform == litehtml::text_transform_uppercase || transform == litehtml::text_transform_lowercase)
        {
            const bool upper = (transform == litehtml::text_transform_uppercase);
            for (char& letter : text)
            {
                const auto value = static_cast<unsigned char>(letter);
                if (value < 0x80)
                {
                    letter = static_cast<char>(upper ? std::toupper(value) : std::tolower(value));
                }
            }
        }
        else if (transform == litehtml::text_transform_capitalize && !text.empty())
        {
            const auto first = static_cast<unsigned char>(text[0]);
            if (first < 0x80)
            {
                text[0] = static_cast<char>(std::toupper(first));
            }
        }
    }

    // ---- list markers -----------------------------------------------------------------------------

    void DreyContainer::draw_list_marker(litehtml::uint_ptr drawContext, const litehtml::list_marker& marker)
    {
        ImDrawList*  drawList = DrawListFrom(drawContext);
        const ImU32  color    = ToImColor(marker.color);
        const ImVec2 center(marker.pos.x + marker.pos.width * 0.5f, marker.pos.y + marker.pos.height * 0.5f);
        const float  radius = std::max(1.5f, marker.pos.width.value() * 0.5f);

        switch (marker.marker_type)
        {
        case litehtml::list_style_type_circle:
            drawList->AddCircle(center, radius, color);
            return;
        case litehtml::list_style_type_square:
            drawList->AddRectFilled(TopLeft(marker.pos), BottomRight(marker.pos), color);
            return;
        case litehtml::list_style_type_disc:
            drawList->AddCircleFilled(center, radius, color);
            return;
        default:
            break;
        }

        // Numbered lists: the number sits to the left of the marker box.
        if (marker.font == 0)
        {
            drawList->AddCircleFilled(center, radius, color);
            return;
        }
        char label[24];
        std::snprintf(label, sizeof(label), "%d.", marker.index);
        const auto*  entry      = reinterpret_cast<const FontEntry*>(marker.font);
        const ImVec2 labelSize  = entry->font->CalcTextSizeA(entry->size, FLT_MAX, 0.0f, label);
        const ImVec2 labelStart(marker.pos.x + marker.pos.width - labelSize.x, center.y - labelSize.y * 0.5f);
        drawList->AddText(entry->font, entry->size, labelStart, color, label);
    }

    // ---- images and style sheets: local only --------------------------------------------------------

    DreyContainer::ImageEntry& DreyContainer::ImageFor(const char* src, const char* baseUrl)
    {
        const std::string source = src ? src : "";
        const std::string key    = std::string(baseUrl ? baseUrl : "") + "\x1f" + source;
        auto found = m_images.find(key);
        if (found != m_images.end())
        {
            return found->second;
        }

        ImageEntry entry;
        static constexpr std::string_view inlinePrefix = "drey-svg:";
        if (source.rfind(inlinePrefix, 0) == 0)
        {
            // An inline <svg> of this page; never a file or an address.
            const std::size_t index = static_cast<std::size_t>(std::strtoul(source.c_str() + inlinePrefix.size(), nullptr, 10));
            if (index < m_inlineSvgs.size())
            {
                entry.svg = m_inlineSvgs[index];
            }
            return m_images.emplace(key, std::move(entry)).first->second;
        }

        const auto file = ResolveLocalResource(source, m_baseFolder.generic_string(), m_host.resourceRoot);
        if (file && IsSvgFile(*file))
        {
            const auto text = ReadLocalText(*file, MaxHtmlBytes);
            entry.svg       = text ? std::shared_ptr<DreySvg>(DreySvg::Parse(*text)) : nullptr;
        }
        else if (file && m_host.loadImage)
        {
            entry.image = m_host.loadImage(*file);
        }
        if (!file)
        {
            ++m_refusedResources;
        }
        return m_images.emplace(key, std::move(entry)).first->second;
    }

    void DreyContainer::load_image(const char* src, const char* baseUrl, bool)
    {
        ImageFor(src, baseUrl);
    }

    void DreyContainer::get_image_size(const char* src, const char* baseUrl, litehtml::size& size)
    {
        const ImageEntry& entry = ImageFor(src, baseUrl);
        size.width  = entry.svg ? entry.svg->Width() : entry.image ? entry.image->width : 0.0f;
        size.height = entry.svg ? entry.svg->Height() : entry.image ? entry.image->height : 0.0f;
    }

    void DreyContainer::draw_image(litehtml::uint_ptr drawContext, const litehtml::background_layer& layer,
                                   const std::string& url, const std::string& baseUrl)
    {
        const ImageEntry& entry = ImageFor(url.c_str(), baseUrl.c_str());
        ImDrawList*       drawList = DrawListFrom(drawContext);
        if (entry.svg)
        {
            drawList->PushClipRect(TopLeft(layer.clip_box), BottomRight(layer.clip_box), true);
            entry.svg->Draw(drawList, TopLeft(layer.origin_box), BottomRight(layer.origin_box), m_host.fonts,
                            ImGui::GetColorU32(ImGuiCol_Text));
            drawList->PopClipRect();
            return;
        }
        if (!entry.image)
        {
            return;
        }
        drawList->PushClipRect(TopLeft(layer.clip_box), BottomRight(layer.clip_box), true);
        drawList->AddImage(entry.image->texture, TopLeft(layer.origin_box), BottomRight(layer.origin_box));
        drawList->PopClipRect();
    }

    void DreyContainer::import_css(std::string& text, const std::string& url, std::string& baseUrl)
    {
        const auto file = ResolveLocalResource(url, baseUrl.empty() ? m_baseFolder.generic_string() : baseUrl,
                                               m_host.resourceRoot);
        const auto css  = file ? ReadLocalText(*file, MaxHtmlBytes) : std::nullopt;
        if (!css)
        {
            ++m_refusedResources;
            return;
        }
        text    = *css;
        baseUrl = file->parent_path().generic_string();
    }

    // ---- backgrounds and borders --------------------------------------------------------------------

    void DreyContainer::draw_solid_fill(litehtml::uint_ptr drawContext, const litehtml::background_layer& layer,
                                        const litehtml::web_color& color)
    {
        if (color.alpha == 0)
        {
            return;
        }
        ImDrawList* drawList = DrawListFrom(drawContext);
        drawList->PushClipRect(TopLeft(layer.clip_box), BottomRight(layer.clip_box), true);
        drawList->AddRectFilled(TopLeft(layer.border_box), BottomRight(layer.border_box), ToImColor(color),
                                CornerRounding(layer.border_radius));
        drawList->PopClipRect();
    }

    void DreyContainer::draw_linear_gradient(litehtml::uint_ptr drawContext, const litehtml::background_layer& layer,
                                             const litehtml::background_layer::linear_gradient& gradient)
    {
        if (gradient.color_points.empty())
        {
            return;
        }
        // ImGui fills two-colour, axis-aligned gradients; use the first and last stop along the main direction.
        const ImU32 startColor = ToImColor(gradient.color_points.front().color);
        const ImU32 endColor   = ToImColor(gradient.color_points.back().color);
        const bool  horizontal = std::fabs(gradient.end.x - gradient.start.x) > std::fabs(gradient.end.y - gradient.start.y);

        ImDrawList* drawList = DrawListFrom(drawContext);
        drawList->PushClipRect(TopLeft(layer.clip_box), BottomRight(layer.clip_box), true);
        drawList->AddRectFilledMultiColor(TopLeft(layer.border_box), BottomRight(layer.border_box), startColor,
                                          horizontal ? endColor : startColor, endColor,
                                          horizontal ? startColor : endColor);
        drawList->PopClipRect();
    }

    void DreyContainer::draw_radial_gradient(litehtml::uint_ptr drawContext, const litehtml::background_layer& layer,
                                             const litehtml::background_layer::radial_gradient& gradient)
    {
        if (!gradient.color_points.empty())
        {
            draw_solid_fill(drawContext, layer, gradient.color_points.back().color);
        }
    }

    void DreyContainer::draw_conic_gradient(litehtml::uint_ptr drawContext, const litehtml::background_layer& layer,
                                            const litehtml::background_layer::conic_gradient& gradient)
    {
        if (!gradient.color_points.empty())
        {
            draw_solid_fill(drawContext, layer, gradient.color_points.front().color);
        }
    }

    void DreyContainer::draw_borders(litehtml::uint_ptr drawContext, const litehtml::borders& borders,
                                     const litehtml::position& drawPosition, bool)
    {
        ImDrawList*  drawList = DrawListFrom(drawContext);
        const ImVec2 topLeft  = TopLeft(drawPosition);
        const ImVec2 bottomRight = BottomRight(drawPosition);

        const bool allSame = SameBorder(borders.left, borders.top) && SameBorder(borders.left, borders.right) &&
                             SameBorder(borders.left, borders.bottom);
        if (allSame && IsVisible(borders.left))
        {
            const float thickness = borders.left.width;
            const float inset     = thickness * 0.5f;
            drawList->AddRect(ImVec2(topLeft.x + inset, topLeft.y + inset),
                              ImVec2(bottomRight.x - inset, bottomRight.y - inset), ToImColor(borders.left.color),
                              CornerRounding(borders.radius), 0, thickness);
            return;
        }

        if (IsVisible(borders.top))
        {
            drawList->AddRectFilled(topLeft, ImVec2(bottomRight.x, topLeft.y + borders.top.width),
                                    ToImColor(borders.top.color));
        }
        if (IsVisible(borders.bottom))
        {
            drawList->AddRectFilled(ImVec2(topLeft.x, bottomRight.y - borders.bottom.width), bottomRight,
                                    ToImColor(borders.bottom.color));
        }
        if (IsVisible(borders.left))
        {
            drawList->AddRectFilled(topLeft, ImVec2(topLeft.x + borders.left.width, bottomRight.y),
                                    ToImColor(borders.left.color));
        }
        if (IsVisible(borders.right))
        {
            drawList->AddRectFilled(ImVec2(bottomRight.x - borders.right.width, topLeft.y), bottomRight,
                                    ToImColor(borders.right.color));
        }
    }

    // ---- clipping, links, viewport ----------------------------------------------------------------

    void DreyContainer::set_clip(const litehtml::position& position, const litehtml::border_radiuses&)
    {
        if (m_activeDrawList)
        {
            m_activeDrawList->PushClipRect(TopLeft(position), BottomRight(position), true);
            ++m_clipDepth;
        }
    }

    void DreyContainer::del_clip()
    {
        if (m_activeDrawList && m_clipDepth > 0)
        {
            m_activeDrawList->PopClipRect();
            --m_clipDepth;
        }
    }

    void DreyContainer::on_anchor_click(const char* url, const litehtml::element::ptr&)
    {
        if (url && *url)
        {
            m_clickedLink = url;
        }
    }

    void DreyContainer::set_cursor(const char* cursor)
    {
        m_wantsHandCursor = (cursor && std::string(cursor) == "pointer");
    }

    void DreyContainer::get_viewport(litehtml::position& viewport) const
    {
        viewport.x      = 0;
        viewport.y      = 0;
        viewport.width  = m_layoutWidth;
        viewport.height = 100000.0f; // a card grows to its content
    }

    void DreyContainer::get_media_features(litehtml::media_features& media) const
    {
        media.type          = litehtml::media_type_screen;
        media.width         = m_layoutWidth;
        media.height        = 100000.0f;
        media.device_width  = m_layoutWidth;
        media.device_height = 100000.0f;
        media.color         = 8;
        media.monochrome    = 0;
        media.color_index   = 0;
        media.resolution    = 96;
    }

    void DreyContainer::get_language(std::string& language, std::string& culture) const
    {
        language = "en";
        culture.clear();
    }
}

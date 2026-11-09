#pragma once

// Drey: SVG drawn as shapes on an ImDrawList, so pictures stay sharp at any size and need no rasteriser.
// Covers what RedSquirrel's own exports write (rect, line, path with M/L/Q, text, an arrow marker) and the usual
// shapes a model writes: g with translate/scale, polyline, polygon, circle, ellipse, path C/S/T/H/V/Z (A as a line),
// fill, stroke, opacity, text-anchor, font-size and bold. No scripts, no links, no external references.

#include "DreyHost.h"

#include <memory>
#include <string>
#include <vector>

namespace redsquirrel::drey
{
    inline constexpr std::size_t MaxSvgShapes = 20000;

    class DreySvg
    {
    public:
        // Nullptr when the text is not SVG or has nothing to draw.
        static std::unique_ptr<DreySvg> Parse(const std::string& svgText);

        // The size it asks for (width/height, else the viewBox).
        float Width() const { return m_width; }
        float Height() const { return m_height; }
        std::size_t ShapeCount() const { return m_shapes.size(); }

        // Fits the picture into the box, keeping its proportions. currentColor follows `textColor`.
        void Draw(ImDrawList* drawList, ImVec2 boxMin, ImVec2 boxMax, const DreyFonts& fonts, ImU32 textColor) const;

        // The words in the picture, for Copy text.
        std::string Text() const;

        struct Shape
        {
            enum class Kind { Polygon, Polyline, Ellipse, Text };
            Kind               kind = Kind::Polyline;
            std::vector<ImVec2> points;         // view-box units; one point for text and ellipses
            ImVec2             radius{};        // ellipse
            ImU32              fill   = 0;      // 0: none
            ImU32              stroke = 0;
            float              strokeWidth = 1.0f;
            bool               fillFollowsText   = false; // currentColor
            bool               strokeFollowsText = false;
            bool               arrowAtEnd        = false;
            ImU32              arrowColor        = 0;      // 0: the line's own colour (context-stroke, currentColor, none given)
            bool               arrowAtStart      = false;  // marker-start, pointing back along the first segment
            ImU32              arrowStartColor   = 0;
            float              rounding          = 0.0f;  // rect rx
            float              arrowLength       = 0.0f;  // view-box units
            std::string        text;
            float              fontSize = 13.0f;
            bool               bold     = false;
            int                anchor   = -1; // text-anchor: -1 start, 0 middle, 1 end
        };

    private:
        std::vector<Shape> m_shapes;
        float              m_viewX = 0.0f;
        float              m_viewY = 0.0f;
        float              m_viewWidth  = 0.0f;
        float              m_viewHeight = 0.0f;
        float              m_width  = 0.0f;
        float              m_height = 0.0f;

        friend class DreySvgBuilder;
    };
}

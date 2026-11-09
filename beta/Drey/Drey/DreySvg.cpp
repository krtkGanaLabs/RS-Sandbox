#include "DreySvg.h"

#include <tinyxml2.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>

namespace redsquirrel::drey
{
    namespace
    {
        constexpr int   MaxDepth       = 32;
        constexpr int   CurveSegments  = 12;
        constexpr float Pi             = 3.14159265f;

        // a c e / b d f: x' = a x + c y + e, y' = b x + d y + f
        struct Affine
        {
            float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;

            ImVec2 Apply(ImVec2 point) const
            {
                return ImVec2(a * point.x + c * point.y + e, b * point.x + d * point.y + f);
            }
            Affine Then(const Affine& inner) const // this * inner
            {
                return { a * inner.a + c * inner.b, b * inner.a + d * inner.b, a * inner.c + c * inner.d,
                         b * inner.c + d * inner.d, a * inner.e + c * inner.f + e, b * inner.e + d * inner.f + f };
            }
            float Scale() const { return std::sqrt(std::fabs(a * d - b * c)); }
        };

        struct Paint
        {
            bool  none         = false;
            bool  currentColor = false;
            ImU32 color        = 0;
        };

        struct Style
        {
            Paint  fill{ false, false, IM_COL32(0, 0, 0, 255) };
            Paint  stroke{ true, false, 0 };
            float  strokeWidth = 1.0f;
            float  opacity     = 1.0f;
            float  fontSize    = 13.0f;
            bool   bold        = false;
            int    anchor      = -1;
            Affine transform;
        };

        float Number(const char* text, float fallback = 0.0f)
        {
            if (text == nullptr || *text == '\0')
            {
                return fallback;
            }
            char*       end   = nullptr;
            const float value = std::strtof(text, &end);
            return (end == text ? fallback : value);
        }

        std::string Trim(std::string text)
        {
            const auto notSpace = [](unsigned char letter) { return !std::isspace(letter); };
            text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
            text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
            return text;
        }

        int HexDigit(char letter)
        {
            if (letter >= '0' && letter <= '9') return letter - '0';
            if (letter >= 'a' && letter <= 'f') return letter - 'a' + 10;
            if (letter >= 'A' && letter <= 'F') return letter - 'A' + 10;
            return -1;
        }

        std::optional<Paint> ParsePaint(std::string text)
        {
            text = Trim(text);
            std::string lower(text);
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
            if (lower.empty())
            {
                return std::nullopt;
            }
            if (lower == "none" || lower == "transparent" || lower.rfind("url(", 0) == 0)
            {
                return Paint{ true, false, 0 }; // gradients and patterns are not drawn
            }
            if (lower == "currentcolor")
            {
                return Paint{ false, true, 0 };
            }
            if (lower[0] == '#')
            {
                std::vector<int> digits;
                for (std::size_t index = 1; index < lower.size(); ++index)
                {
                    const int digit = HexDigit(lower[index]);
                    if (digit < 0)
                    {
                        return std::nullopt;
                    }
                    digits.push_back(digit);
                }
                if (digits.size() == 3)
                {
                    return Paint{ false, false, IM_COL32(digits[0] * 17, digits[1] * 17, digits[2] * 17, 255) };
                }
                if (digits.size() == 6 || digits.size() == 8)
                {
                    const int alpha = digits.size() == 8 ? digits[6] * 16 + digits[7] : 255;
                    return Paint{ false, false,
                                  IM_COL32(digits[0] * 16 + digits[1], digits[2] * 16 + digits[3], digits[4] * 16 + digits[5], alpha) };
                }
                return std::nullopt;
            }
            if (lower.rfind("rgb", 0) == 0)
            {
                const std::size_t open = lower.find('(');
                float             channels[4] = { 0, 0, 0, 1 };
                int               count       = 0;
                const char*       cursor      = lower.c_str() + (open == std::string::npos ? lower.size() : open + 1);
                while (*cursor != '\0' && count < 4)
                {
                    char* end = nullptr;
                    channels[count] = std::strtof(cursor, &end);
                    if (end == cursor)
                    {
                        ++cursor;
                        continue;
                    }
                    if (*end == '%')
                    {
                        channels[count] *= 2.55f;
                        ++end;
                    }
                    ++count;
                    cursor = end;
                }
                if (count >= 3)
                {
                    const auto clamp = [](float value) { return static_cast<int>(std::clamp(value, 0.0f, 255.0f)); };
                    return Paint{ false, false, IM_COL32(clamp(channels[0]), clamp(channels[1]), clamp(channels[2]),
                                                         clamp(channels[3] * 255.0f)) };
                }
                return std::nullopt;
            }
            static const std::map<std::string, ImU32> named = {
                { "black", IM_COL32(0, 0, 0, 255) },        { "white", IM_COL32(255, 255, 255, 255) },
                { "red", IM_COL32(255, 0, 0, 255) },        { "green", IM_COL32(0, 128, 0, 255) },
                { "blue", IM_COL32(0, 0, 255, 255) },       { "gray", IM_COL32(128, 128, 128, 255) },
                { "grey", IM_COL32(128, 128, 128, 255) },   { "orange", IM_COL32(255, 165, 0, 255) },
                { "yellow", IM_COL32(255, 255, 0, 255) },   { "purple", IM_COL32(128, 0, 128, 255) },
                { "teal", IM_COL32(0, 128, 128, 255) },     { "navy", IM_COL32(0, 0, 128, 255) },
                { "silver", IM_COL32(192, 192, 192, 255) }, { "lightgray", IM_COL32(211, 211, 211, 255) },
                { "darkgray", IM_COL32(169, 169, 169, 255) },
            };
            const auto found = named.find(lower);
            return (found == named.end() ? std::nullopt : std::optional<Paint>(Paint{ false, false, found->second }));
        }

        // Reads "translate(10,20) scale(2) rotate(30) matrix(...)".
        Affine ParseTransform(const char* text)
        {
            Affine result;
            if (text == nullptr)
            {
                return result;
            }
            const std::string source(text);
            std::size_t       position = 0;
            while (position < source.size())
            {
                const std::size_t open  = source.find('(', position);
                const std::size_t close = source.find(')', open == std::string::npos ? position : open);
                if (open == std::string::npos || close == std::string::npos)
                {
                    break;
                }
                const std::string  name = Trim(source.substr(position, open - position));
                std::vector<float> values;
                const std::string  arguments = source.substr(open + 1, close - open - 1);
                for (const char* cursor = arguments.c_str(); *cursor != '\0';)
                {
                    char*       end   = nullptr;
                    const float value = std::strtof(cursor, &end);
                    if (end == cursor)
                    {
                        ++cursor;
                        continue;
                    }
                    values.push_back(value);
                    cursor = end;
                }
                Affine step;
                if (name == "translate" && !values.empty())
                {
                    step.e = values[0];
                    step.f = values.size() > 1 ? values[1] : 0.0f;
                }
                else if (name == "scale" && !values.empty())
                {
                    step.a = values[0];
                    step.d = values.size() > 1 ? values[1] : values[0];
                }
                else if (name == "rotate" && !values.empty())
                {
                    const float angle = values[0] * Pi / 180.0f;
                    Affine      rotation{ std::cos(angle), std::sin(angle), -std::sin(angle), std::cos(angle), 0, 0 };
                    if (values.size() >= 3)
                    {
                        const Affine to{ 1, 0, 0, 1, values[1], values[2] };
                        const Affine back{ 1, 0, 0, 1, -values[1], -values[2] };
                        rotation = to.Then(rotation).Then(back);
                    }
                    step = rotation;
                }
                else if (name == "matrix" && values.size() == 6)
                {
                    step = { values[0], values[1], values[2], values[3], values[4], values[5] };
                }
                result   = result.Then(step);
                position = close + 1;
                while (position < source.size() && (std::isspace(static_cast<unsigned char>(source[position])) || source[position] == ','))
                {
                    ++position;
                }
            }
            return result;
        }

        // style="fill:#fff; stroke-width:2" as attribute pairs.
        std::map<std::string, std::string> StyleProperties(const tinyxml2::XMLElement& element)
        {
            std::map<std::string, std::string> properties;
            for (const tinyxml2::XMLAttribute* attribute = element.FirstAttribute(); attribute; attribute = attribute->Next())
            {
                properties[attribute->Name()] = attribute->Value();
            }
            if (const char* inline_style = element.Attribute("style"))
            {
                const std::string text(inline_style);
                std::size_t       position = 0;
                while (position < text.size())
                {
                    const std::size_t end   = std::min(text.find(';', position), text.size());
                    const std::string pair  = text.substr(position, end - position);
                    const std::size_t colon = pair.find(':');
                    if (colon != std::string::npos)
                    {
                        properties[Trim(pair.substr(0, colon))] = Trim(pair.substr(colon + 1));
                    }
                    position = end + 1;
                }
            }
            return properties;
        }

        float LengthOf(const std::map<std::string, std::string>& properties, const char* name, float fallback)
        {
            const auto found = properties.find(name);
            return (found == properties.end() ? fallback : Number(found->second.c_str(), fallback));
        }

        ImU32 WithOpacity(ImU32 color, float opacity)
        {
            const float alpha = static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(opacity, 0.0f, 1.0f);
            return ((color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(alpha + 0.5f) << IM_COL32_A_SHIFT));
        }

        std::string TextOf(const tinyxml2::XMLElement& element)
        {
            std::string text;
            for (const tinyxml2::XMLNode* child = element.FirstChild(); child; child = child->NextSibling())
            {
                if (const tinyxml2::XMLText* words = child->ToText())
                {
                    text += words->Value();
                }
                else if (const tinyxml2::XMLElement* inner = child->ToElement())
                {
                    text += TextOf(*inner);
                }
            }
            return Trim(text);
        }
    }

    class DreySvgBuilder
    {
    public:
        explicit DreySvgBuilder(DreySvg& svg)
            : m_svg(svg)
        {
        }

        // The first real colour on the marker or inside it. 0 when there is none, or when it is context-stroke,
        // context-fill or currentColor: the arrow then takes the colour of the line it ends.
        static ImU32 MarkerColor(const tinyxml2::XMLElement& element, int depth)
        {
            if (depth > MaxDepth)
            {
                return 0;
            }
            const auto properties = StyleProperties(element);
            for (const char* key : { "fill", "stroke" })
            {
                const auto found = properties.find(key);
                if (found == properties.end())
                {
                    continue;
                }
                if (found->second.rfind("context-", 0) == 0)
                {
                    return 0;
                }
                if (const auto paint = ParsePaint(found->second); paint && !paint->none && !paint->currentColor)
                {
                    return paint->color;
                }
            }
            for (const tinyxml2::XMLElement* child = element.FirstChildElement(); child; child = child->NextSiblingElement())
            {
                if (const ImU32 color = MarkerColor(*child, depth + 1); color != 0)
                {
                    return color;
                }
            }
            return 0;
        }

        // "url(#a)", "url('#a')", "url( \"#a\" )" -> "a".
        static std::string MarkerId(const std::string& reference)
        {
            const std::size_t hash = reference.find('#');
            if (hash == std::string::npos)
            {
                return {};
            }
            const std::size_t end = reference.find_first_of("'\") \t", hash + 1);
            return reference.substr(hash + 1, end == std::string::npos ? std::string::npos : end - hash - 1);
        }

        void CollectMarkers(const tinyxml2::XMLElement& element, int depth)
        {
            if (depth > MaxDepth)
            {
                return;
            }
            if (std::strcmp(element.Name(), "marker") == 0 && element.Attribute("id"))
            {
                // Defined anywhere in the picture, before or after the lines that use it: markers are collected first.
                const bool userSpace = element.Attribute("markerUnits") && std::strcmp(element.Attribute("markerUnits"), "userSpaceOnUse") == 0;
                m_markers[element.Attribute("id")] = { MarkerColor(element, 0), Number(element.Attribute("markerWidth"), 3.0f), userSpace };
            }
            for (const tinyxml2::XMLElement* child = element.FirstChildElement(); child; child = child->NextSiblingElement())
            {
                CollectMarkers(*child, depth + 1);
            }
        }

        void Walk(const tinyxml2::XMLElement& element, Style style, int depth)
        {
            if (depth > MaxDepth || m_svg.m_shapes.size() >= MaxSvgShapes)
            {
                return;
            }
            const std::string name = element.Name();
            static const char* const skipped[] = { "defs", "marker", "script", "style", "foreignObject", "image", "use",
                                                   "title", "desc", "metadata", "clipPath", "mask", "linearGradient",
                                                   "radialGradient", "pattern", "symbol", "filter" };
            for (const char* skip : skipped)
            {
                if (name == skip)
                {
                    return;
                }
            }

            const auto properties = StyleProperties(element);
            Apply(properties, style);
            if (const char* transform = element.Attribute("transform"))
            {
                style.transform = style.transform.Then(ParseTransform(transform));
            }

            if (name == "rect")
            {
                const float x = LengthOf(properties, "x", 0), y = LengthOf(properties, "y", 0);
                const float width = LengthOf(properties, "width", 0), height = LengthOf(properties, "height", 0);
                if (width > 0 && height > 0)
                {
                    DreySvg::Shape shape = Base(style, properties, DreySvg::Shape::Kind::Polygon);
                    shape.points   = { Map(style, { x, y }), Map(style, { x + width, y }), Map(style, { x + width, y + height }),
                                       Map(style, { x, y + height }) };
                    shape.rounding = std::max(LengthOf(properties, "rx", 0), LengthOf(properties, "ry", 0)) * style.transform.Scale();
                    Add(std::move(shape));
                }
            }
            else if (name == "line")
            {
                DreySvg::Shape shape = Base(style, properties, DreySvg::Shape::Kind::Polyline);
                shape.fill   = 0;
                shape.points = { Map(style, { LengthOf(properties, "x1", 0), LengthOf(properties, "y1", 0) }),
                                 Map(style, { LengthOf(properties, "x2", 0), LengthOf(properties, "y2", 0) }) };
                Add(std::move(shape));
            }
            else if (name == "polyline" || name == "polygon")
            {
                DreySvg::Shape shape =
                    Base(style, properties, name == "polygon" ? DreySvg::Shape::Kind::Polygon : DreySvg::Shape::Kind::Polyline);
                const auto points = properties.find("points");
                if (points != properties.end())
                {
                    std::vector<float> numbers = Numbers(points->second);
                    for (std::size_t index = 0; index + 1 < numbers.size(); index += 2)
                    {
                        shape.points.push_back(Map(style, { numbers[index], numbers[index + 1] }));
                    }
                }
                if (shape.points.size() >= 2)
                {
                    Add(std::move(shape));
                }
            }
            else if (name == "circle" || name == "ellipse")
            {
                const float radiusX = name == "circle" ? LengthOf(properties, "r", 0) : LengthOf(properties, "rx", 0);
                const float radiusY = name == "circle" ? radiusX : LengthOf(properties, "ry", 0);
                if (radiusX > 0 && radiusY > 0)
                {
                    DreySvg::Shape shape = Base(style, properties, DreySvg::Shape::Kind::Ellipse);
                    shape.points = { Map(style, { LengthOf(properties, "cx", 0), LengthOf(properties, "cy", 0) }) };
                    const float scale = style.transform.Scale();
                    shape.radius = ImVec2(radiusX * scale, radiusY * scale);
                    Add(std::move(shape));
                }
            }
            else if (name == "path")
            {
                const auto data = properties.find("d");
                if (data != properties.end())
                {
                    AddPath(data->second, style, properties);
                }
            }
            else if (name == "text")
            {
                DreySvg::Shape shape = Base(style, properties, DreySvg::Shape::Kind::Text);
                shape.text           = TextOf(element);
                const tinyxml2::XMLElement* span = element.FirstChildElement("tspan");
                const float x = LengthOf(properties, "x", span ? Number(span->Attribute("x")) : 0.0f);
                const float y = LengthOf(properties, "y", span ? Number(span->Attribute("y")) : 0.0f);
                shape.points   = { Map(style, { x, y }) };
                shape.fontSize = style.fontSize * style.transform.Scale();
                shape.bold     = style.bold;
                shape.anchor   = style.anchor;
                shape.stroke   = 0;
                if (!shape.text.empty())
                {
                    Add(std::move(shape));
                }
                return; // tspans are part of the text
            }

            for (const tinyxml2::XMLElement* child = element.FirstChildElement(); child; child = child->NextSiblingElement())
            {
                Walk(*child, style, depth + 1);
            }
        }

    private:
        struct Marker
        {
            ImU32 color     = 0;     // 0: the line's colour
            float width     = 3.0f;
            bool  userSpace = false; // markerUnits="userSpaceOnUse": width is not scaled by the stroke
        };

        static std::vector<float> Numbers(const std::string& text)
        {
            std::vector<float> numbers;
            for (const char* cursor = text.c_str(); *cursor != '\0';)
            {
                char*       end   = nullptr;
                const float value = std::strtof(cursor, &end);
                if (end == cursor)
                {
                    ++cursor;
                    continue;
                }
                numbers.push_back(value);
                cursor = end;
            }
            return numbers;
        }

        static ImVec2 Map(const Style& style, ImVec2 point)
        {
            return style.transform.Apply(point);
        }

        static void Apply(const std::map<std::string, std::string>& properties, Style& style)
        {
            auto paintOf = [&](const char* key, Paint& paint) {
                const auto found = properties.find(key);
                if (found != properties.end())
                {
                    if (const auto parsed = ParsePaint(found->second))
                    {
                        paint = *parsed;
                    }
                }
            };
            paintOf("fill", style.fill);
            paintOf("stroke", style.stroke);
            style.strokeWidth = LengthOf(properties, "stroke-width", style.strokeWidth);
            style.opacity *= LengthOf(properties, "opacity", 1.0f);
            style.fontSize = LengthOf(properties, "font-size", style.fontSize);
            if (const auto weight = properties.find("font-weight"); weight != properties.end())
            {
                style.bold = weight->second == "bold" || weight->second == "bolder" || Number(weight->second.c_str()) >= 600;
            }
            if (const auto anchor = properties.find("text-anchor"); anchor != properties.end())
            {
                style.anchor = anchor->second == "middle" ? 0 : anchor->second == "end" ? 1 : -1;
            }
        }

        DreySvg::Shape Base(const Style& style, const std::map<std::string, std::string>& properties, DreySvg::Shape::Kind kind)
        {
            DreySvg::Shape shape;
            shape.kind              = kind;
            const float fillOpacity   = style.opacity * LengthOf(properties, "fill-opacity", 1.0f);
            const float strokeOpacity = style.opacity * LengthOf(properties, "stroke-opacity", 1.0f);
            shape.fill              = style.fill.none ? 0 : WithOpacity(style.fill.color, fillOpacity);
            shape.fillFollowsText   = !style.fill.none && style.fill.currentColor;
            shape.stroke            = style.stroke.none ? 0 : WithOpacity(style.stroke.color, strokeOpacity);
            shape.strokeFollowsText = !style.stroke.none && style.stroke.currentColor;
            shape.strokeWidth       = style.strokeWidth * style.transform.Scale();

            for (const char* key : { "marker-end", "marker-start" })
            {
                const auto reference = properties.find(key);
                if (reference == properties.end())
                {
                    continue;
                }
                const auto found = m_markers.find(MarkerId(reference->second));
                if (found == m_markers.end())
                {
                    continue;
                }
                const float length = found->second.userSpace ? found->second.width : found->second.width * shape.strokeWidth;
                shape.arrowLength  = std::max(shape.arrowLength, length);
                if (std::strcmp(key, "marker-end") == 0)
                {
                    shape.arrowAtEnd = true;
                    shape.arrowColor = found->second.color;
                }
                else
                {
                    shape.arrowAtStart    = true;
                    shape.arrowStartColor = found->second.color;
                }
            }
            return shape;
        }

        void Add(DreySvg::Shape shape)
        {
            if (m_svg.m_shapes.size() < MaxSvgShapes)
            {
                m_svg.m_shapes.push_back(std::move(shape));
            }
        }

        void AddPath(const std::string& data, const Style& style, const std::map<std::string, std::string>& properties)
        {
            std::vector<ImVec2> points;
            ImVec2 current{}, start{}, lastControl{};
            char   previous = 0;
            bool   closed   = false;

            auto flush = [&](bool isClosed) {
                if (points.size() >= 2)
                {
                    DreySvg::Shape shape = Base(style, properties, isClosed ? DreySvg::Shape::Kind::Polygon : DreySvg::Shape::Kind::Polyline);
                    if (!isClosed)
                    {
                        shape.fill = 0; // open paths are drawn as lines
                        shape.fillFollowsText = false;
                    }
                    else
                    {
                        shape.arrowAtEnd   = false;
                        shape.arrowAtStart = false;
                    }
                    for (const ImVec2& point : points)
                    {
                        shape.points.push_back(Map(style, point));
                    }
                    Add(std::move(shape));
                }
                points.clear();
            };

            const char* cursor  = data.c_str();
            char        command = 0;
            auto next = [&](float& value) {
                while (*cursor != '\0' && (std::isspace(static_cast<unsigned char>(*cursor)) || *cursor == ','))
                {
                    ++cursor;
                }
                char* end = nullptr;
                value     = std::strtof(cursor, &end);
                if (end == cursor)
                {
                    return false;
                }
                cursor = end;
                return true;
            };

            while (*cursor != '\0')
            {
                while (*cursor != '\0' && (std::isspace(static_cast<unsigned char>(*cursor)) || *cursor == ','))
                {
                    ++cursor;
                }
                if (*cursor == '\0')
                {
                    break;
                }
                if (std::isalpha(static_cast<unsigned char>(*cursor)))
                {
                    command = *cursor++;
                }
                else if (command == 0)
                {
                    break; // numbers before any command
                }
                const bool relative = std::islower(static_cast<unsigned char>(command)) != 0;
                const char upper    = static_cast<char>(std::toupper(static_cast<unsigned char>(command)));
                const ImVec2 origin = relative ? current : ImVec2(0, 0);
                float values[7] = {};
                auto  read = [&](int count) {
                    for (int index = 0; index < count; ++index)
                    {
                        if (!next(values[index]))
                        {
                            return false;
                        }
                    }
                    return true;
                };

                if (upper == 'Z')
                {
                    flush(true);
                    closed  = true;
                    current = start;
                    points.push_back(current);
                    previous = upper;
                    command  = 0;
                    continue;
                }
                bool ok = true;
                switch (upper)
                {
                case 'M':
                    ok = read(2);
                    if (ok)
                    {
                        flush(false);
                        current = ImVec2(origin.x + values[0], origin.y + values[1]);
                        start   = current;
                        points.push_back(current);
                        command = relative ? 'l' : 'L'; // following pairs are lines
                    }
                    break;
                case 'L':
                    ok = read(2);
                    if (ok)
                    {
                        current = ImVec2(origin.x + values[0], origin.y + values[1]);
                        points.push_back(current);
                    }
                    break;
                case 'H':
                    ok = read(1);
                    if (ok)
                    {
                        current.x = origin.x + values[0];
                        points.push_back(current);
                    }
                    break;
                case 'V':
                    ok = read(1);
                    if (ok)
                    {
                        current.y = (relative ? current.y : 0.0f) + values[0];
                        points.push_back(current);
                    }
                    break;
                case 'Q':
                case 'T':
                {
                    ImVec2 control;
                    if (upper == 'Q')
                    {
                        ok = read(4);
                        control = ImVec2(origin.x + values[0], origin.y + values[1]);
                        values[0] = values[2];
                        values[1] = values[3];
                    }
                    else
                    {
                        ok = read(2);
                        control = (previous == 'Q' || previous == 'T') ? ImVec2(2 * current.x - lastControl.x, 2 * current.y - lastControl.y) : current;
                    }
                    if (ok)
                    {
                        const ImVec2 end(origin.x + values[0], origin.y + values[1]);
                        for (int step = 1; step <= CurveSegments; ++step)
                        {
                            const float t = static_cast<float>(step) / CurveSegments, u = 1.0f - t;
                            points.push_back(ImVec2(u * u * current.x + 2 * u * t * control.x + t * t * end.x,
                                                    u * u * current.y + 2 * u * t * control.y + t * t * end.y));
                        }
                        lastControl = control;
                        current     = end;
                    }
                    break;
                }
                case 'C':
                case 'S':
                {
                    ImVec2 first, second;
                    if (upper == 'C')
                    {
                        ok = read(6);
                        first  = ImVec2(origin.x + values[0], origin.y + values[1]);
                        second = ImVec2(origin.x + values[2], origin.y + values[3]);
                        values[0] = values[4];
                        values[1] = values[5];
                    }
                    else
                    {
                        ok = read(4);
                        first  = (previous == 'C' || previous == 'S') ? ImVec2(2 * current.x - lastControl.x, 2 * current.y - lastControl.y) : current;
                        second = ImVec2(origin.x + values[0], origin.y + values[1]);
                        values[0] = values[2];
                        values[1] = values[3];
                    }
                    if (ok)
                    {
                        const ImVec2 end(origin.x + values[0], origin.y + values[1]);
                        for (int step = 1; step <= CurveSegments; ++step)
                        {
                            const float t = static_cast<float>(step) / CurveSegments, u = 1.0f - t;
                            const float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
                            points.push_back(ImVec2(a * current.x + b * first.x + c * second.x + d * end.x,
                                                    a * current.y + b * first.y + c * second.y + d * end.y));
                        }
                        lastControl = second;
                        current     = end;
                    }
                    break;
                }
                case 'A':
                    ok = read(7); // arcs are drawn as a straight line to their end
                    if (ok)
                    {
                        current = ImVec2(origin.x + values[5], origin.y + values[6]);
                        points.push_back(current);
                    }
                    break;
                default:
                    ok = false;
                    break;
                }
                if (!ok)
                {
                    break; // malformed data: keep what was read
                }
                previous = upper;
            }
            flush(false);
            (void)closed;
        }

        DreySvg&                      m_svg;
        std::map<std::string, Marker> m_markers;
    };

    std::unique_ptr<DreySvg> DreySvg::Parse(const std::string& svgText)
    {
        tinyxml2::XMLDocument document;
        if (document.Parse(svgText.c_str(), svgText.size()) != tinyxml2::XML_SUCCESS)
        {
            return nullptr;
        }
        const tinyxml2::XMLElement* root = document.RootElement();
        if (root == nullptr || std::strcmp(root->Name(), "svg") != 0)
        {
            return nullptr;
        }

        auto svg = std::make_unique<DreySvg>();
        if (const char* viewBox = root->Attribute("viewBox"))
        {
            float values[4] = {};
            int   count     = 0;
            for (const char* cursor = viewBox; *cursor != '\0' && count < 4;)
            {
                char* end = nullptr;
                values[count] = std::strtof(cursor, &end);
                if (end == cursor)
                {
                    ++cursor;
                    continue;
                }
                ++count;
                cursor = end;
            }
            if (count == 4 && values[2] > 0 && values[3] > 0)
            {
                svg->m_viewX = values[0];
                svg->m_viewY = values[1];
                svg->m_viewWidth  = values[2];
                svg->m_viewHeight = values[3];
            }
        }
        const char* widthText  = root->Attribute("width");
        const char* heightText = root->Attribute("height");
        const bool  isPercent  = (widthText && std::strchr(widthText, '%')) || (heightText && std::strchr(heightText, '%'));
        svg->m_width  = isPercent ? 0.0f : Number(widthText, 0.0f);
        svg->m_height = isPercent ? 0.0f : Number(heightText, 0.0f);
        if (svg->m_viewWidth <= 0 && svg->m_width > 0 && svg->m_height > 0)
        {
            svg->m_viewWidth  = svg->m_width;
            svg->m_viewHeight = svg->m_height;
        }
        if (svg->m_width <= 0 || svg->m_height <= 0)
        {
            svg->m_width  = svg->m_viewWidth;
            svg->m_height = svg->m_viewHeight;
        }

        DreySvgBuilder builder(*svg);
        builder.CollectMarkers(*root, 0);
        Style rootStyle;
        builder.Walk(*root, rootStyle, 0);

        if (svg->m_shapes.empty())
        {
            return nullptr;
        }
        if (svg->m_viewWidth <= 0 || svg->m_viewHeight <= 0)
        {
            // No size at all: use the bounds of what is drawn.
            ImVec2 low(1e9f, 1e9f), high(-1e9f, -1e9f);
            for (const Shape& shape : svg->m_shapes)
            {
                for (const ImVec2& point : shape.points)
                {
                    low  = ImVec2(std::min(low.x, point.x - shape.radius.x), std::min(low.y, point.y - shape.radius.y));
                    high = ImVec2(std::max(high.x, point.x + shape.radius.x), std::max(high.y, point.y + shape.radius.y));
                }
            }
            svg->m_viewX = low.x;
            svg->m_viewY = low.y;
            svg->m_viewWidth  = std::max(1.0f, high.x - low.x);
            svg->m_viewHeight = std::max(1.0f, high.y - low.y);
            svg->m_width  = svg->m_viewWidth;
            svg->m_height = svg->m_viewHeight;
        }
        return svg;
    }

    void DreySvg::Draw(ImDrawList* drawList, ImVec2 boxMin, ImVec2 boxMax, const DreyFonts& fonts, ImU32 textColor) const
    {
        const float boxWidth  = boxMax.x - boxMin.x;
        const float boxHeight = boxMax.y - boxMin.y;
        if (boxWidth <= 0 || boxHeight <= 0 || m_viewWidth <= 0 || m_viewHeight <= 0)
        {
            return;
        }
        const float  scale = std::min(boxWidth / m_viewWidth, boxHeight / m_viewHeight);
        const ImVec2 offset(boxMin.x + (boxWidth - m_viewWidth * scale) * 0.5f - m_viewX * scale,
                            boxMin.y + (boxHeight - m_viewHeight * scale) * 0.5f - m_viewY * scale);
        auto toScreen = [&](ImVec2 point) { return ImVec2(offset.x + point.x * scale, offset.y + point.y * scale); };

        ImFont* regular = fonts.regular ? fonts.regular : ImGui::GetFont();
        ImFont* bold    = fonts.bold ? fonts.bold : regular;

        drawList->PushClipRect(boxMin, boxMax, true);
        std::vector<ImVec2> screen;
        for (const Shape& shape : m_shapes)
        {
            const ImU32 fill   = shape.fillFollowsText ? textColor : shape.fill;
            const ImU32 stroke = shape.strokeFollowsText ? textColor : shape.stroke;
            const float width  = std::max(1.0f, shape.strokeWidth * scale);

            screen.clear();
            for (const ImVec2& point : shape.points)
            {
                screen.push_back(toScreen(point));
            }

            switch (shape.kind)
            {
            case Shape::Kind::Polygon:
                if (shape.rounding > 0.0f && screen.size() == 4 && screen[0].y == screen[1].y && screen[1].x == screen[2].x)
                {
                    const float rounding = shape.rounding * scale;
                    if (fill != 0) drawList->AddRectFilled(screen[0], screen[2], fill, rounding);
                    if (stroke != 0) drawList->AddRect(screen[0], screen[2], stroke, rounding, 0, width);
                    break;
                }
                if (fill != 0 && screen.size() >= 3) drawList->AddConcavePolyFilled(screen.data(), static_cast<int>(screen.size()), fill);
                if (stroke != 0) drawList->AddPolyline(screen.data(), static_cast<int>(screen.size()), stroke, ImDrawFlags_Closed, width);
                break;
            case Shape::Kind::Polyline:
                if (stroke != 0 && screen.size() >= 2)
                {
                    drawList->AddPolyline(screen.data(), static_cast<int>(screen.size()), stroke, ImDrawFlags_None, width);
                }
                break;
            case Shape::Kind::Ellipse:
                if (fill != 0) drawList->AddEllipseFilled(screen[0], ImVec2(shape.radius.x * scale, shape.radius.y * scale), fill);
                if (stroke != 0) drawList->AddEllipse(screen[0], ImVec2(shape.radius.x * scale, shape.radius.y * scale), stroke, 0.0f, 0, width);
                break;
            case Shape::Kind::Text:
            {
                ImFont*      font     = shape.bold ? bold : regular;
                const float  size     = std::max(1.0f, shape.fontSize * scale);
                const ImVec2 textSize = font->CalcTextSizeA(size, FLT_MAX, 0.0f, shape.text.c_str());
                const float  x        = screen[0].x - (shape.anchor == 0 ? textSize.x * 0.5f : shape.anchor == 1 ? textSize.x : 0.0f);
                drawList->AddText(font, size, ImVec2(x, screen[0].y - size * 0.8f), fill != 0 ? fill : textColor, shape.text.c_str());
                break;
            }
            }

            // Arrows at the ends of an open line, along its first and last segments.
            if (shape.kind == Shape::Kind::Polyline && screen.size() >= 2)
            {
                const auto drawArrow = [&](ImVec2 tip, ImVec2 from, ImU32 color) {
                    const float dx = tip.x - from.x, dy = tip.y - from.y;
                    const float length = std::sqrt(dx * dx + dy * dy);
                    if (length <= 0.001f)
                    {
                        return;
                    }
                    const float  arrow = std::max(6.0f, shape.arrowLength * scale);
                    const ImVec2 along(dx / length, dy / length);
                    const ImVec2 side(-along.y, along.x);
                    const ImVec2 back(tip.x - along.x * arrow, tip.y - along.y * arrow);
                    drawList->AddTriangleFilled(tip, ImVec2(back.x + side.x * arrow * 0.5f, back.y + side.y * arrow * 0.5f),
                                                ImVec2(back.x - side.x * arrow * 0.5f, back.y - side.y * arrow * 0.5f),
                                                color != 0 ? color : (stroke != 0 ? stroke : textColor));
                };
                if (shape.arrowAtEnd)
                {
                    drawArrow(screen.back(), screen[screen.size() - 2], shape.arrowColor);
                }
                if (shape.arrowAtStart)
                {
                    drawArrow(screen.front(), screen[1], shape.arrowStartColor);
                }
            }
        }
        drawList->PopClipRect();
    }

    std::string DreySvg::Text() const
    {
        std::string words;
        for (const Shape& shape : m_shapes)
        {
            if (shape.kind == Shape::Kind::Text)
            {
                words += (words.empty() ? "" : "\n") + shape.text;
            }
        }
        return words;
    }
}

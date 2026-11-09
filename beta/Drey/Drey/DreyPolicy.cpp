#include "DreyPolicy.h"

#include <cctype>
#include <fstream>
#include <system_error>

namespace redsquirrel::drey
{
    namespace
    {
        std::filesystem::path PathFromUtf8(const std::string& text)
        {
            return std::filesystem::path(std::u8string(text.begin(), text.end()));
        }

        // Drops a "#fragment" or "?query" so "page.css?v=2" names the file.
        std::string WithoutQuery(const std::string& url)
        {
            const std::size_t cut = url.find_first_of("?#");
            return (cut == std::string::npos ? url : url.substr(0, cut));
        }

        bool IsInside(const std::filesystem::path& candidate, const std::filesystem::path& root)
        {
            auto rootPart      = root.begin();
            auto candidatePart = candidate.begin();
            for (; rootPart != root.end(); ++rootPart, ++candidatePart)
            {
                if (rootPart->empty())
                {
                    continue; // trailing separator
                }
                if (candidatePart == candidate.end() || *candidatePart != *rootPart)
                {
                    return false;
                }
            }
            return true;
        }
    }

    bool HasScheme(const std::string& url)
    {
        const std::size_t colon = url.find(':');
        if (colon == std::string::npos || colon == 0)
        {
            return false;
        }
        for (std::size_t index = 0; index < colon; ++index)
        {
            const unsigned char letter = static_cast<unsigned char>(url[index]);
            if (!std::isalnum(letter) && letter != '+' && letter != '-' && letter != '.')
            {
                return false; // a colon later in a path, not a scheme
            }
        }
        const bool isDriveLetter = (colon == 1 && std::isalpha(static_cast<unsigned char>(url[0])));
        return !isDriveLetter;
    }

    std::optional<std::filesystem::path> ResolveLocalResource(const std::string& src, const std::string& baseUrl,
                                                              const std::filesystem::path& resourceRoot)
    {
        if (resourceRoot.empty() || src.empty() || HasScheme(src) || HasScheme(baseUrl))
        {
            return std::nullopt;
        }
        if (src.rfind("\\\\", 0) == 0 || src.rfind("//", 0) == 0)
        {
            return std::nullopt; // UNC share or protocol-relative url
        }

        std::error_code error;
        const std::filesystem::path root = std::filesystem::weakly_canonical(resourceRoot, error);
        if (error)
        {
            return std::nullopt;
        }

        const std::filesystem::path source = PathFromUtf8(WithoutQuery(src));
        std::filesystem::path       joined;
        if (source.is_absolute() || source.has_root_name())
        {
            joined = source;
        }
        else
        {
            std::filesystem::path base = baseUrl.empty() ? root : PathFromUtf8(WithoutQuery(baseUrl));
            if (base.is_relative())
            {
                base = root / base;
            }
            if (base.has_filename() && base.has_extension())
            {
                base = base.parent_path(); // base names a page, not a folder
            }
            joined = base / source;
        }

        const std::filesystem::path resolved = std::filesystem::weakly_canonical(joined, error);
        if (error || !IsInside(resolved, root))
        {
            return std::nullopt;
        }
        return resolved;
    }

    std::optional<std::string> ReadLocalText(const std::filesystem::path& file, std::size_t maxBytes)
    {
        std::error_code   error;
        const std::uintmax_t fileSize = std::filesystem::file_size(file, error);
        if (error || fileSize > maxBytes)
        {
            return std::nullopt;
        }
        std::ifstream stream(file, std::ios::binary);
        if (!stream)
        {
            return std::nullopt;
        }
        std::string text(static_cast<std::size_t>(fileSize), '\0');
        stream.read(text.data(), static_cast<std::streamsize>(fileSize));
        if (!stream)
        {
            return std::nullopt;
        }
        return text;
    }
}

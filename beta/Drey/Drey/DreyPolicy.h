#pragma once

// Drey: what an HTML card may load. Nothing from the network, nothing outside the resource root.

#include <filesystem>
#include <optional>
#include <string>

namespace redsquirrel::drey
{
    // Largest HTML text a card accepts, and the most cards a feed keeps.
    inline constexpr std::size_t MaxHtmlBytes = 2 * 1024 * 1024;
    inline constexpr std::size_t MaxCards     = 64;

    // Resolves src against baseUrl into a file inside resourceRoot.
    // Refuses any scheme (http:, https:, ftp:, file:, data:, javascript:, ...), UNC paths,
    // and anything that leaves resourceRoot. An empty resourceRoot refuses everything.
    std::optional<std::filesystem::path> ResolveLocalResource(const std::string& src, const std::string& baseUrl,
                                                              const std::filesystem::path& resourceRoot);

    // Reads a text file the policy allowed, up to maxBytes. Empty on failure.
    std::optional<std::string> ReadLocalText(const std::filesystem::path& file, std::size_t maxBytes);

    // True when the url names a scheme ("x:"), which Drey never loads itself.
    bool HasScheme(const std::string& url);
}

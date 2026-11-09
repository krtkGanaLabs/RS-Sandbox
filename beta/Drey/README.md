# Drey (beta): HTML cards for RedSquirrel

A drey is a squirrel's nest. Drey shows generated HTML (model answers, reports, explain views) as scrollable cards in any ImGui window, drawn with [litehtml](https://github.com/litehtml/litehtml). It works fully offline, so it suits APACE too.

This folder builds on its own. Nothing in RSCore, `ui/imgui` or the main CMake refers to it yet.

## What it does
- **Cards**: one card per page, with title, source, a "blocked" hint and a close button. Pages follow the ImGui theme (dark and light) and re-lay out when the width changes.
- **Inject from anywhere**: `DreyFeed::Inject()` is safe from any thread (a flow run, a command). The UI thread takes queued pages once per frame. This is the same rule as RSCore: callers queue, the owner acts.
- **HTML and CSS**: headings, lists, tables, code, borders, rounded boxes and simple gradients (two colours). Local style sheets and images are supported.
- **Links**: Drey never follows a link itself. `openLink(url)` goes to the host, which can open an Atlas page, a file, or nothing.

## Safety
- No JavaScript (litehtml has none), no forms posting anywhere, no network code.
- Images and `<link>` style sheets load only from inside `DreyHost::resourceRoot`. Drey refuses every URL scheme (`http:`, `https:`, `file:`, `data:`, `javascript:` …), UNC paths, protocol-relative URLs and `..` escapes. An empty root loads nothing.
- Limits: 2 MB per page (a larger page becomes a notice card) and 64 cards (the oldest are dropped).
- `third_party/litehtml` and its bundled gumbo build with warnings off. Drey's own code builds with `/W4 /WX` or `-Wall -Wextra -Werror`.

## Files
| File | Role |
|---|---|
| `Drey/DreyHost.h` | What the host gives: fonts, image loader, link handler, resource root, font size |
| `Drey/DreyPolicy.*` | Local-only resource rule, size limits |
| `Drey/DreyContainer.*` | litehtml drawing callbacks on `ImDrawList` (text, borders, fills, images, clipping, list markers) |
| `Drey/DreyCard.*` | One page: layout per width, drawing, hover and clicks, theme CSS |
| `Drey/DreyFeed.*` | The scrollable card column, `Inject`, `InjectFile` |
| `Tests/DreyTests.cpp` | 10 tests on headless ImGui: policy, layout, drawing, link click, images, threads, limits |
| `third_party/litehtml` | Vendored, pinned commit in `VERSION.txt` (BSD-3; gumbo Apache-2.0) |

## Build and test
```
cmake -S beta/Drey -B build/drey -DDREY_BUILD_TESTS=ON
cmake --build build/drey
ctest --test-dir build/drey
```
By default, ImGui and googletest come from the repository's `third_party/` folder. To use other copies, set `DREY_IMGUI_DIR` / `DREY_GTEST_DIR`, or point `DREY_IMGUI_TARGET` at a host's ImGui target.

Verified on Linux (g++ 13, ImGui 1.92.3): 10 of 10 tests pass, and the tests are clean under ASan/UBSan. Not built with MSVC yet.

## Using it
```cpp
redsquirrel::drey::DreyHost host;
host.fonts        = { regularFont, boldFont, italicFont, boldItalicFont, monoFont };
host.resourceRoot = workspaceFolder;                   // reports, pictures
host.loadImage    = [](const std::filesystem::path& file) { return LoadTexture(file); };  // PNG, or SVG via Atlas
host.openLink     = [](const std::string& url) { OpenRedSquirrelPage(url); };

redsquirrel::drey::DreyFeed feed(host);
feed.Inject({ "Impact of Axis::Home", html, "agent", workspaceFolder });   // any thread
feed.Draw("##pages");                                                     // UI thread, each frame
```

## Merge plan (later, one step at a time)
1. Build `beta/Drey` with MSVC on Windows and run the tests.
2. Add an app request `show_html` (like `show_picture`) and a command `ui/show_html` at Navigate tier with arguments title, html or file, and source. The command calls `DreyFeed::Inject`.
3. Add a "Pages" tab or place in the reader that draws the feed. Give it RedSquirrel's fonts, the texture loader the Atlas already uses, and `openLink` routed to `open_page` / `open_file`.
4. Show `export_report` HTML files through `InjectFile`.
5. For APACE: add the four `.cpp` files plus litehtml (it ships `litehtml.vcxproj`) to the variant project, with no precompiled header, like RedSquirrel's UI sources.

## Known limits (beta)
- Only two-colour linear gradients; radial and conic gradients draw as one colour. ImGui uses the largest corner radius for all four corners.
- Background images stretch to their box (no repeat). Dotted and dashed borders draw solid.
- No text selection or copy inside a page yet.
- Bold and italic need the host's fonts; without them, bold is drawn twice with a 1 px offset and italic shows upright.

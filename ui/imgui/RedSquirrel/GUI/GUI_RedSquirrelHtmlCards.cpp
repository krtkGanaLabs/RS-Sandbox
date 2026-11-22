#include "GUI_RedSquirrelHtmlCards.h"

#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelPaths.h"
#include "imgui.h"

#ifdef REDSQUIRREL_WITH_DREY
#include <algorithm>
#include <vector>

#include "Drey/DreyFeed.h"
#include "GUI_RedSquirrelPictureFile.h"
#include "imgui_internal.h"   // RegisterUserTexture
#else
namespace redsquirrel::drey
{
	class DreyFeed   // nothing to own without Drey; complete so the unique_ptr can be destroyed
	{
	};
}
#endif

namespace redsquirrel
{
#ifdef REDSQUIRREL_WITH_DREY
	GUI_RedSquirrelHtmlCards::GUI_RedSquirrelHtmlCards() = default;
	GUI_RedSquirrelHtmlCards::~GUI_RedSquirrelHtmlCards() = default;

	void GUI_RedSquirrelHtmlCards::MakeFeed(const std::filesystem::path& root)
	{
		drey::DreyHost host;
		host.fonts.monospace = codeFont;
		host.resourceRoot = root;
		host.loadImage = [](const std::filesystem::path& file) -> std::optional<drey::DreyImage>
		{
			std::vector<unsigned char> rgba;
			int width = 0;
			int height = 0;
			if (!ReadPictureFile(file, 1600, rgba, width, height))
			{
				return std::nullopt;
			}
			// Kept for the app's life, like the screenshots' thumbnails: cards are few and small.
			ImTextureData* texture = IM_NEW(ImTextureData)();
			texture->Create(ImTextureFormat_RGBA32, width, height);
			std::copy(rgba.begin(), rgba.end(), texture->Pixels);
			texture->UseColors = true;
			ImGui::RegisterUserTexture(texture);
			return (drey::DreyImage{ texture->GetTexRef(), static_cast<float>(width), static_cast<float>(height) });
		};
		host.openLink = [this](const std::string& link)
		{
			if (openLink)
			{
				openLink(link);
			}
		};
		feed = std::make_unique<drey::DreyFeed>(std::move(host));
		feedRoot = root;
	}

	bool GUI_RedSquirrelHtmlCards::Show(const std::filesystem::path& root, const std::string& title, const std::string& html,
		const std::string& file, const std::string& source, std::string& error)
	{
		if (!feed || feedRoot != root)
		{
			MakeFeed(root);
		}
		if (!html.empty())
		{
			feed->Inject({ title, html, source, root });
		}
		else if (!feed->InjectFile(root / FromUtf8(file), source))
		{
			error = "Could not read " + file + " as a page inside the repository. Check that the file exists and is HTML.";
			return false;
		}
		open = true;
		return true;
	}

	void GUI_RedSquirrelHtmlCards::Draw(const RedSquirrelTheme& theme)
	{
		if (!open || !feed)
		{
			return;
		}
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(720.0f), theme.metrics.Scaled(640.0f)), ImGuiCond_FirstUseEver);
		if (BeginFloatingWindow(theme, ICON_FA_WINDOW_RESTORE "  Pages from agents###htmlCards", &open))
		{
			feed->TakePending();
			if (feed->CardCount() == 0)
			{
				TextDisabledWrapped("No pages yet. An agent sends one with ui/show_html.");
			}
			feed->Draw("##dreyFeed");
		}
		ImGui::End();
	}
#else
	GUI_RedSquirrelHtmlCards::GUI_RedSquirrelHtmlCards() = default;
	GUI_RedSquirrelHtmlCards::~GUI_RedSquirrelHtmlCards() = default;

	void GUI_RedSquirrelHtmlCards::MakeFeed(const std::filesystem::path&)
	{
	}

	bool GUI_RedSquirrelHtmlCards::Show(const std::filesystem::path&, const std::string&, const std::string&, const std::string&,
		const std::string&, std::string& error)
	{
		error = "This build has no HTML cards (REDSQUIRREL_WITH_DREY is off)";
		return false;
	}

	void GUI_RedSquirrelHtmlCards::Draw(const RedSquirrelTheme&)
	{
	}
#endif
}

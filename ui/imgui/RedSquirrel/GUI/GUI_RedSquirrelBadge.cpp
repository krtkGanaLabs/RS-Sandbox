#include "GUI_RedSquirrelBadge.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "GUI_RedSquirrelPictureFile.h"
#include "GUI_RedSquirrelSquirrel.h"
#include "GUI_RedSquirrelWidgets.h"
#include "imgui_internal.h"
#include "RedSquirrelBadge128.h"
#include "RedSquirrelBadge32.h"
#include "RedSquirrelBadge64.h"

namespace redsquirrel
{
	namespace
	{
		// One texture per size, made on first use; null when the picture could not be read.
		ImTextureData* BadgeTexture(int which)
		{
			static ImTextureData* textures[3] = {};
			static bool tried[3] = {};
			if (tried[which])
				return textures[which];
			tried[which] = true;
			static const unsigned char* const kBytes[3] = { RedSquirrelBadge32, RedSquirrelBadge64, RedSquirrelBadge128 };
			static const unsigned int kSizes[3] = { RedSquirrelBadge32Size, RedSquirrelBadge64Size, RedSquirrelBadge128Size };
			std::vector<unsigned char> rgba;
			int width = 0;
			int height = 0;
			if (!ReadPictureBytes(kBytes[which], kSizes[which], 4096, rgba, width, height))
				return nullptr;
			ImTextureData* texture = IM_NEW(ImTextureData)();
			texture->Create(ImTextureFormat_RGBA32, width, height);
			std::copy(rgba.begin(), rgba.end(), texture->Pixels);
			texture->UseColors = true;
			ImGui::RegisterUserTexture(texture);
			textures[which] = texture;
			return texture;
		}
	}

	bool DrawRailBadge(ImDrawList* drawList, ImVec2 topLeft, float size, BadgeState state, const RedSquirrelTheme& theme, double timeSeconds)
	{
		if (theme.Crisp())
		{
			// The crisp look draws the mark itself, the same figure as everywhere else, and lets it carry the state: it
			// flicks its tail while work runs, the ring opens when it waits for the person, it fades when something failed
			// or the app is offline. No dot: a green dot beside "offline" said two things at once.
			const squirrel::State shown = state == BadgeState::Working ? squirrel::State::Working : state == BadgeState::Waiting ? squirrel::State::Needs
				: state == BadgeState::Failed ? squirrel::State::Failed : state == BadgeState::Offline ? squirrel::State::Still : squirrel::State::Idle;
			DrawSquirrel(drawList, ImVec2(std::floor(topLeft.x), std::floor(topLeft.y)), size, shown, theme, timeSeconds, 1000.0f);
			return true;
		}
		// The smallest picture at least as large as the pixels it covers: sharp at 1x and 2x alike.
		const float pixels = size * ImGui::GetIO().DisplayFramebufferScale.x;
		const int which = pixels <= 32.5f ? 0 : pixels <= 64.5f ? 1 : 2;
		ImTextureData* texture = BadgeTexture(which);
		if (texture == nullptr)
			return false;
		const ImVec2 min(std::floor(topLeft.x), std::floor(topLeft.y));
		drawList->AddImage(texture->GetTexRef(), min, ImVec2(min.x + size, min.y + size));
		// The dot sits in the picture's cut-out: centre (51, 51), radius 7.5 of 64.
		const float unit = size / 64.0f;
		const ImVec2 centre(min.x + 51.0f * unit, min.y + 51.0f * unit);
		const Token tone = state == BadgeState::Failed ? Token::Error : state == BadgeState::Working ? Token::Warning
			: state == BadgeState::Waiting ? Token::Accent : state == BadgeState::Offline ? Token::TextMuted : Token::Success;
		drawList->AddCircleFilled(centre, 7.5f * unit, ToU32(theme.Get(tone)), 24);
		if (state == BadgeState::Working && !theme.metrics.reduceMotion)
		{
			// Work running: a thin arc turning round the dot, inside the cut-out.
			const float start = static_cast<float>(std::fmod(timeSeconds * 3.2, 6.2831853));
			drawList->PathArcTo(centre, 9.4f * unit, start, start + 2.2f, 20);
			drawList->PathStroke(ToU32(theme.Get(tone)), ImDrawFlags_None, (std::max)(1.0f, 1.2f * unit));
		}
		return true;
	}
}

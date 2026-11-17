#pragma once

#include <cstdint>
#include <string>

#include "RedSquirrelClipboardQueue.h"

namespace redsquirrel
{
	// The system clipboard without ever blocking the UI thread.
	//
	// Windows: OpenClipboard waits on whichever program holds the clipboard (clipboard history, a clipboard monitor, remote desktop), so
	// a write can take hundreds of milliseconds. Writes go to a thread of their own (newest request wins), and are read back there; the
	// UI thread only looks at the results. ImGui's own clipboard functions are replaced by ClipboardInstall: ImGui::SetClipboardText
	// (every Copy button of the app) queues the text, ImGui::GetClipboardText makes one attempt that does not wait and otherwise
	// answers from the text last seen. Other platforms: the write is synchronous, through ImGui as before, and reported at once.

	// Once, after the ImGui context and its platform backend exist. Does nothing outside Windows.
	void ClipboardInstall();

	// Queues the text (valid UTF-8) and returns the request's sequence number. Where the write is synchronous it is done on return.
	std::uint64_t ClipboardWrite(const std::string& text);

	// The oldest write result not taken yet (call once per frame until false).
	bool ClipboardTakeResult(ClipboardWriteResult& result);
}

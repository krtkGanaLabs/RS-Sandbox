#pragma once

#include <string>

namespace redsquirrel
{
	// Which item (a conversation, say) the UI wants open while its content is read on the background queue
	// (threading model, rule 6: what the person just clicked wins). UI thread only.
	//
	//   guard.Begin(id);                                  // the click: id is wanted and loading
	//   UiBackground::Instance().Post([id] { read...; ToUi([id] { if (!guard.Finish(id)) return; show; }); });
	//   guard.Loading()                                   // true until the wanted item's content is shown
	//   guard.Leave();                                    // the person went elsewhere (a new chat, another repository)
	class OpenGuard
	{
	public:
		void Begin(const std::string& id)
		{
			wanted = id;
			loading = id;
		}
		void Leave()
		{
			wanted.clear();
			loading.clear();
		}
		// The content of `id` has arrived. True when it is still the wanted one and may be shown; false when the person
		// moved on meanwhile (nothing to show, and nothing changes for the item now wanted).
		bool Finish(const std::string& id)
		{
			if (id != wanted)
				return false;
			loading.clear();
			return true;
		}
		bool Loading() const { return (!loading.empty() && loading == wanted); }
		const std::string& Wanted() const { return wanted; }

	private:
		std::string wanted;
		std::string loading;
	};
}

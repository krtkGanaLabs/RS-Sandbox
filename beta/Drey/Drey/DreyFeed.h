#pragma once

// Drey: a scrollable column of HTML cards.
// Inject() may be called from any thread (a flow run, a command); everything else runs on the UI thread,
// which takes the queued pages once per frame. Same rule as RSCore: callers queue, the owner acts.

#include "DreyCard.h"

#include <mutex>
#include <vector>

namespace redsquirrel::drey
{
    class DreyFeed
    {
    public:
        explicit DreyFeed(DreyHost host);

        DreyFeed(const DreyFeed&)            = delete;
        DreyFeed& operator=(const DreyFeed&) = delete;

        // Any thread. Pages over MaxHtmlBytes become a short notice card instead.
        void Inject(DreyCardContent content);

        // Any thread. Reads an .html file inside the resource root and injects it. False when refused.
        bool InjectFile(const std::filesystem::path& file, const std::string& source);

        // UI thread: draws the feed into the remaining space of the current window.
        void Draw(const char* id);

        // UI thread.
        std::size_t CardCount() const { return m_cards.size(); }
        const DreyCard& CardAt(std::size_t index) const { return *m_cards[index]; }
        void Clear() { m_cards.clear(); }

        // UI thread: moves queued pages into cards (Draw does this too; tests call it directly).
        void TakePending();

    private:
        void DrawCard(std::size_t index, float width, bool& removeRequested);

        DreyHost                               m_host;
        std::mutex                             m_pendingMutex;
        std::vector<DreyCardContent>           m_pending; // guarded by m_pendingMutex
        std::vector<std::unique_ptr<DreyCard>> m_cards;
        std::string                            m_themeCss;
    };
}

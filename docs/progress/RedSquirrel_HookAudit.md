# UI hook audit (9 Nov 2026)

Every UI element's backend link was checked: the callbacks panels hand out, the app requests that commands and agents
send, and the events the core sends back.

## Callbacks between panels

These were checked:

- every `Set…` hook of a GUI class: the Atlas, chat, navigator, review, memory, code view, screenshots and flows;
- every `std::function` member;
- the Home actions.

Result:

- Each hook is set by the main window or by its owner.
- Each place that uses a hook first checks that it is set, so a click never calls an empty hook.
- `GUI_RedSquirrelAtlas::SetCompanionSpace` and `GUI_RedSquirrelMascot::SetLabelRightAligned` were never called;
  both are removed.

## App requests (commands and agents → window)

| request | from | handled |
| --- | --- | --- |
| open_file | ui/open_file | opens the file in the Atlas |
| pin_file | ui/pin_file | pins to the open chat; with no chat open, a new chat starts with the file pinned |
| show_picture | ui/show_picture | draws the picture in the Atlas |
| show_place | ui/show_place | Home, Atlas, PR, Memory, Flows (shown as Chains) or Settings in front |
| open_page | ui/open_page | the Atlas page by key |
| screenshot | ui/screenshot, the camera, Ctrl+Shift+S | a PNG and a thumbnail, cropped to the panel |

## Events (core → window)

There are 47 event types:

- **Handled (33):** each is handled by the panel that asked for it.
- **Fixed in this sweep (1): Health.** A request that throws in the core came back as a failed Health event that no
  panel listened to, so the failure was lost. The header now says "A request failed" in the error colour for
  12 seconds, and its tooltip gives the reason.
- **Asked for nowhere (2): Atlas and Sequence.** `GetAtlas` and `ReadSequence` are bridge requests no panel makes
  today. The Atlas reads its pages through `ReadAtlasPage`. Sequence diagrams wait for their panel.
- **Never sent (11), now removed:** FileContent, FileOutline, NewConversation, ListConversations, Messages, AskStage,
  AskToken, AskContext, Pending, GraphQueries and GraphQuery were left over from the Python backend; the chat and
  the graph go through the core session directly.

## Still open

- Nothing from this audit. The Atlas and Sequence requests stay for the panels that will ask for them.

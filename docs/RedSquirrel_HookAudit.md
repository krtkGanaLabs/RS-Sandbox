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
- `GUI_RedSquirrelAtlas::SetCompanionSpace` is never called and stays at 0. The companion moved to the side bar, so
  nothing lost space; it is left in as harmless.
- `GUI_RedSquirrelMascot::SetLabelRightAligned` is an option nobody uses at the moment.

## App requests (commands and agents → window)

| request | from | handled |
| --- | --- | --- |
| open_file | ui/open_file | opens the file in the Atlas |
| pin_file | ui/pin_file | pins to the open chat; with no chat open it is dropped (the command still says "pinned") |
| show_picture | ui/show_picture | draws the picture in the Atlas |
| show_place | ui/show_place | Home, Atlas, PR, Memory, Flows or Settings in front |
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
- **Never sent (11):** FileContent, FileOutline, NewConversation, ListConversations, Messages, AskStage, AskToken,
  AskContext, Pending, GraphQueries and GraphQuery. These are left over from the Python backend: the chat and the
  graph now go through the core session directly, and nothing sends them. They can be removed with the bridge
  clean-up.

## Still open

- A pin with no chat open could start a chat, or say so, instead of being dropped.

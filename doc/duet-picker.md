# Duet conversation picker

Run `harbor --picker` to start the actual CLI conversation picker. Search uses Harbor’s existing conversation-name filter. Rows use message activity for recency. Enter chooses a conversation, then Enter opens it in that terminal. A mouse click opens it directly. Escape cancels the picker.

A terminal host can request one action instead of opening the chat:

```
harbor --picker --picker-result /absolute/private/invocation/result.json --picker-slots 1,2
```

Enter chooses a conversation, followed by Enter for a float or an allowed digit for placement. Clicking returns a float action. The CLI exits its UI and restores terminal input before publishing the result. Hosted mode reads no per-window draft state and writes none. It shares the existing backend rather than opening another Telegram account connection.

The host creates a private invocation directory. The result must not already exist; the CLI publishes it atomically without replacing existing data. JSON uses `schema: "pcl.duet.picker-result.v1"` and `action: "cancel"`, `"float"` or `"assign"`. A selected action also carries decimal `chatID`, `topicID` (zero for no topic), `profileID`, `title`, and `slot` (zero for float). Under the Duet catalogue environment, the profile is the opaque local account token already accepted by `--open-profile`.

For workspace readiness that arrives after the popup opens, pass `--picker-context /absolute/private/invocation/context` instead of static slots. The host atomically writes:

```
pcl.duet.picker.context.v1
ready\t1
slots\t1,2
```

The separators shown as `\t` are literal tab characters. `ready\t0` disables assignments while preserving float selection. The CLI rereads this context when showing destinations or receiving a destination digit. The app retains and applies its first displayed slot revisions through its existing assignment operation; this file supplies availability rather than inventing revisions.

`--picker-preview-lines 1` or `2` controls the preview rows. The terminal’s own foreground and background remain in effect. Normal chat windows retain their existing appearance.

## The picker file

Under the Duet catalogue environment, Harbor also writes `pcl.harbor.picker.v3` to the path in `DUET_HARBOR_PICKER_SNAPSHOT`, which Duet reads for ⌘K. After the header come one `folder` line per Telegram folder (hex profile, the folder's number and hex name, in Telegram's order), then one row per chat: hex profile, chat id, topic id (0 for none), last activity in ms, hex name, hex room, unread, hex preview, person, pinned, and the chat's folder numbers, comma-separated (PCL-2239).

Since 0.1.47 each row ends with one more field, for a forum topic: 1 when it is the account's own (it wrote there, or a message there tags it or replies to it), 0 when Harbor's searches of the whole forum found it is not, and empty when that is not known yet; other rows leave it empty (PCL-2436, Teren's messages 14465 and 14466 in the Duet lead's thread 2822). A reader takes a row without it as not known, because an older Harbor backend can outlive a Duet update and keep writing rows without it.

Since 0.1.48 each row ends with four more fields after that one (PCL-2294): Telegram's unread count, its unread mention count (Telegram counts a reply to the account's message as a mention), 1 when the conversation is muted in Telegram and 0 when it is not, and the hex preview of its newest unread mention or reply. Muted is the conversation's own setting or, when it uses the default, Telegram's default for its kind of chat or, for a forum topic, its forum's. Each field is empty when not known: the preview until the backend's search for it answers, or when that search fails, and all four from an older Harbor backend. Wherever the counts are known, the row's unread field is 1 exactly when the unread count is above 0. A reader takes a row without these fields, or with them empty, as not known, because a window can be attached to an older Harbor backend, for example one whose last window from before a Duet update had not yet closed.

Since 0.1.48 the backend sends each chat's name with the chat's details, so every Harbor window, a float included, has every chat's name whenever it attached. It also tells each window when it has answered that window's whole chat list: every chat's details and every page of each forum's topics, a page that failed or hit a flood wait counted as answered and ending that forum's read. A Telegram window writes the two files only after that, so a float or a pane restarted in Now writes nothing until its whole list has reached it, and its first write matches what the windows already running have, except a chat that left the main list after they started, which they still hold; at Duet's launch the main window's first write is the whole list (PCL-2294). A forum whose read stopped at a failed page has the topics read before it, and the others join as Telegram reports changes to them. A window that attaches late reads every forum's pages itself; the topic pages sent to every window on a Telegram change add rows but never mark a list as loaded. A row with no name, such as a chat with a deleted account, is left out as before. A window on an older Harbor backend, which sends neither, writes from its first chat list, as before 0.1.48.

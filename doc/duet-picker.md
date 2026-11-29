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

# Harbor jobs

Harbor lets its user hold Telegram conversations in a terminal.

1. Read and write messages with native media, mouse, paste and keyboard behavior. Long loaded history keeps rapid typing and text selection responsive, without losing or reordering input.
2. Keep each conversation and topic’s draft, reply/edit context, cursor and reading position while the user temporarily visits a Desk view.
3. Reach actions through the existing Commands menu with Option-/ (also Ctrl+O, Cmd+O or the clickable `⌥/ commands` target) from any draft. A plain `/` and all other printable draft text remain literal, even in an empty draft.
4. When used with Office Desk, offer Desk’s accepted controls without changing Telegram identity or restarting remote seats. Harbor without Desk remains ordinary Harbor.
5. Show messages as their sender formatted them: bold, italic, underline, strikethrough, code, block and expandable quotes, spoilers and named links, with exact text through edits and cache reloads. Spoilers stay hidden until revealed, including in previews and reply excerpts.
6. Copy exactly what was meant: one chosen code block without markup or wrapping, or the whole message as its sender wrote it.
7. Visit the message a reply refers to, even when it is older than loaded history, and return to the former reading position with the draft, cursor and reply/edit context unchanged.
8. Search the current conversation or forum topic on Telegram and visit pinned messages, then return. No match, failure and no answer are distinct, and a local-only search never claims full-history coverage. Opening pins never pins or unpins.
9. React with a reaction the selected message actually allows; opening the chooser sends nothing, and late replies never apply to another conversation or message. Choose which of a message’s real link destinations to open.
10. See which conversation is open: its name heads the screen and titles the terminal. Normal connected state shows no brand or status row; only connecting or authenticating is shown. While reading older messages, new incoming messages show one count-only bar (`↓ N new messages`, Ctrl+G) above the composer; Ctrl+G or a click goes to the latest and keeps the draft, reply/edit and attachments.

11. See incoming Telegram typing as an animated three-dot bubble below the latest message. Activity is specific to the account and conversation or topic, clears on provider stop, provider expiry, reply or disconnect, and stays out of older history without moving the draft. Reduced motion keeps the dots still.

Source: PCL-1467, Teren’s incoming typing request in Telegram 11355.

Source: PCL-1302, Teren’s accepted interaction in Telegram9890 and implementation instruction9944. The shipped hook is `HARBOR_DESK_COMMANDS` (Commands entries run as argv on Harbor's own terminal, Ctrl+O opens the same menu from any draft). It composes the retained offline handoff experiment's design onto current Harbor, without that experiment's build shims. Desk’s lead owns cross-repository delivery; no broader Harbor takeover is commissioned.

Source for 10 and the Option-/ change to 3: PCL-1378, Teren’s request in Telegram 10553 and approved new-message indicator A (PCL-1311).

Source for 5–9: PCL-1312, Teren’s acceptance of all six proposals in Telegram 10014. They live in the existing message actions, More message tools and Commands, with transient choosers; there is no new permanent chrome.

12. Recognize a picture as soon as its message appears, with the largest Telegram rendition downloaded automatically into the local cache only for visible messages. Click its thumbnail once to save that rendition to the configured Downloads folder and open the saved file in macOS Preview, including while the download is finishing. Click the filename to save without opening Preview. When used with Desk Focus, allow this explicitly opened Preview until a deliberate Harbor input or Office observes the return from Preview. A raw terminal focus notification alone does not establish that return.

Sources: PCL-1302, Teren’s automatic-download ruling in Telegram 11705 and Preview and Focus acceptance in Telegram 11707. PCL-1607, Teren’s Downloads correction in Telegram 13038.

13. Paste photos directly into the current draft. Keep the caption and caret in the composer, show pending photos above it, and let the user preview or remove each one before they send. Keep the staged photos with their chat when the user switches conversations in the window, and with the draft text when the window closes and the chat is opened again.

Source: PCL-1612, Teren’s inline photo request in Telegram 13127. PCL-550, Teren’s report in Telegram 13508 that a reopened draft had lost its screenshot.

14. Keep a forum topic that Telegram reports closed out of the conversation files Duet reads for ⌘K (`conversations-v1.tsv` and the picker file), so a closed topic gives no row there. It stays in Harbor's own chat list, and it returns to the files when Telegram reopens it.

Source: PCL-2275, Teren’s report in Telegram 14260 that typing "sbf" in ⌘K listed four rows, one of them the closed topic "SBF (PA-534)".

15. Tell Duet, in the picker file it reads, the account's Telegram folders by number and name and which folders each chat is in, kept current as chats join or leave a folder while Harbor runs, so Duet's ⌘K can list only the chats of the folder its user picks.

Source: PCL-2239, Amelia's request in Donna DM 999 (relayed in Donna CNS b86abd72): "i want to structure it such that duet only shows my pcl chats and not my personal ones is that possible".

16. Tell Duet, in the picker file it reads, which forum topics are the account's own: topics where it wrote a message, or where a message tags it or replies to it, found from Telegram's search of the whole forum and kept current while Harbor runs, so Duet's ⌘K can list only the account's own topics while nothing is typed. A topic not known yet is listed, so a search that fails or has not finished hides nothing.

Source: PCL-2436, Teren's "go 2" in Duet lead thread 2822 message 14465, choosing that the list holds only his topics, and message 14466, that searching still finds every topic.

17. Tell Duet, in the picker file it reads, what Telegram counts for each chat and forum topic: its unread messages, its unread mentions (Telegram counts a reply to the account's message as a mention), whether it is muted in Telegram, by its own setting or by Telegram's default for its kind of chat or its forum, and the start of its newest unread mention or reply, all kept current from Telegram's own updates while Harbor runs, so Duet can show which chats wait on its user, with no judgment of its own.

Source: PCL-2294, Teren's message 14332 in the Duet lead's thread 2822 (comment a1d88b1b), agreeing that a chat waits on a principal when it is not muted and has an unread reply to them or tag of them, or is their door's chat with anything unread, and his message 14307 there: "if i look at duet telegram mac it gives me a better sense of who needs my attention when i have a moment".

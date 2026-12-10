# Harbor 0.1.45

1. A forum topic that Telegram reports closed no longer appears in the conversation files Duet reads for ⌘K. It stays in Harbor's own chat list. When Telegram reopens the topic, it returns to the files.
2. The session carries one new appended event, which tells each window whether every fetched forum topic is closed. Every other message keeps the 0.1.44 contract. A 0.1.45 window accepts backends from 0.1.31 to 0.1.44; an older backend never sends the event, so its windows list every topic as before.
3. The picker file's format is unchanged.

#pragma once
#include "find.h"
#include "format.h"
#include "mention.h"
#include "picker.h"
#include "typing.h"
#include "deskhost.h"
#include "deskstrip.h"
#include "deskupdate.h"
#include "uicontrol.h"
#include "protocol.h"
#include "input.h"
#include "appearance.h"
#include "theme.h"
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <ncurses.h>
#include <optional>
#include <set>
#include <string>
#include <termios.h>
#include <vector>

class HarborMedia;
class Harbor
{
public:
  Harbor();
  ~Harbor();
  void Init();
  void Cleanup();
  void Run();
  void AddProtocol(std::shared_ptr<Protocol>);
  std::unordered_map<std::string, std::shared_ptr<Protocol>> Protocols();
  void Receive(std::shared_ptr<ServiceMessage>);
  static void KeyDump();
  // Shared-session window: per-view state slot (0 keeps the existing harbor-state file) and the
  // hook that hands the terminal to the session backend once an auth prompt has suspended ncurses.
  void SetSession(int p_Slot, std::function<void()> p_OnAuthSuspended, const std::string& p_Generation, bool p_ChatNames);
  void SetPicker(const HarborPickerOptions&);
  std::string PickerResult() const;
  void SetInitialChat(const std::string& p_Profile, const std::string& p_Conversation, const std::string& p_Message = {});

private:
  HarborPickerOptions m_Picker;
  std::string m_PickerConversation, m_PickerResult;
  bool m_PickerLoaded = false;
  void PickerDestinations();
  void CompletePicker(const std::string&, int = 0);
  std::string StatePath() const;
  std::string LegacyStatePath() const;
  std::string StableStatePath() const;
  void TryDeskUpdate();
  int64_t m_LastInput = HarborDeskUpdate::Now();
  bool m_StableStateUsable = true;
  struct termios m_InitialTerminalMode = {};
  bool m_HaveInitialTerminalMode = false;
  bool m_Remote = false;
  int m_Slot = 0;
  std::function<void()> m_OnAuthSuspended;
  struct Conversation
  {
    std::string profile, id, name;
    HarborTyping typing;
    std::map<std::string, ChatMessage> messages;
    std::map<std::string, std::string> picturesToSave;
    // A file row clicked while a download Harbor started for another reason runs: saved when it finishes.
    std::map<std::string, std::string> filesToSave;
    // The copy each attachment was saved to, by message. It outlives a restart, so a saved row keeps
    // offering Show in Finder while that copy is still there.
    std::map<std::string, std::string> savedFiles;
    std::vector<std::string> order;
    std::wstring draft;
    // Composer undo: each entry is the draft and caret before one edit. A run of typing is one entry.
    struct Edit { std::wstring draft; size_t cursor = 0; };
    std::vector<Edit> undo, redo;
    bool undoTyping = false;
    std::vector<std::string> draftImages;
    size_t draftImageOffset = 0;
    size_t cursor = 0;
    bool cursorAtRowEnd = false; // transient visual affinity at a soft-wrap boundary
    std::wstring draftBeforeEdit;
    size_t cursorBeforeEdit = 0;
    std::string replyBeforeEdit;
    std::string selected, reply, editing, marked;
    std::vector<ChatMessage> recovery;
    std::string restoreAnchor;
    int restoreOffset = 0;
    int scroll = 0;
    int unseen = 0;
    int historyStalls = 0;
    int64_t historyRetryAt = 0;
    bool follow = true, loaded = false, more = true, fetching = false, unread = false;
    int64_t last = 0, actualLast = 0;
    std::string preview;
    bool previewNative = false; // preview came from native text: show it literally, never parse it
    // one-to-one with a person, and pinned in the main list: what Duet's Hide Personal Chats reads from the picker file
    bool person = false, pinned = false;
    // a forum topic Telegram reports closed: left out of the two files Duet reads for ⌘K, still listed in Harbor's own list
    bool closed = false;
    // What Telegram counts for it, as the backend last sent it (PCL-2294); `counted` is false until a backend that sends
    // the counts has sent them, and then the picker file's unread field comes from unreadCount, not from `unread`
    bool counted = false, muted = false, mentionPreviewNative = false;
    int unreadCount = 0, mentionCount = 0;
    std::string mentionPreview; // preview of the newest unread mention or reply; empty while not known
    // per-message presentation the user chose: revealed spoilers, expanded quotes
    std::set<std::string> revealed, expanded;
    // messages fetched out of sequence (reply originals, search hits) older than loaded history;
    // history paging continues from the oldest contiguous message instead
    std::set<std::string> detached;
    // reading position to return to after visiting a reply original, search result or pin
    struct Mark
    {
      bool set = false, follow = true, browse = false;
      bool landed = false; // a visit reached its message; until then a failed visit forgets the mark
      std::string selected, anchor, returnKey;
      int scroll = 0, offset = 0;
    } back;
    std::string visit; // message to show once it arrives
    int64_t visitUntil = 0;
  };
  // An asynchronous chooser request bound to its profile, conversation and message; replies that
  // do not match the open chooser are ignored.
  struct Pending
  {
    std::string key, msgId, query;
    bool pinned = false;
    int64_t token = 0, until = 0;
  };
  struct Row
  {
    std::wstring text;
    std::string id;
    bool sent = false, header = false;
    bool quote = false, timestamp = false;
    std::wstring reactions = {}; // a time row's reactions, drawn at its left
    std::vector<unsigned> styles = {};
    std::vector<size_t> sources = {};
    bool attachment = false;
    int copyCode = -1;
    int keyboardRow = -1; // one row of the message's inline buttons
  };
  struct Option
  {
    std::string label, hint;
    std::function<void()> run;
    std::string key = {}, time = {}, preview = {};
  };
  struct Hit
  {
    int y, x, w;
    std::string type, value;
    int code = -1;
  };
  std::mutex m_Mutex;
  std::deque<std::shared_ptr<ServiceMessage>> m_Events;
  std::unordered_map<std::string, std::shared_ptr<Protocol>> m_Protocols;
  std::map<std::string, std::map<std::string, ContactInfo>> m_Contacts;
  std::map<std::string, Conversation> m_Chats, m_SavedStates;
  std::string m_LastState, m_RestoreChat;
  std::string m_PinnedChat; // exact fork route for the lifetime of an explicitly pinned pane
  std::string m_InitialChat, m_InitialProfile, m_InitialRouteStatus, m_InitialMessage;
  int64_t m_InitialRouteUntil = 0;
  HarborUiControl::Server m_UiControl;
  uint64_t m_PreviewSequence = 0;
  bool m_PreviewActive = false;
  std::deque<std::pair<std::string, bool>> m_PreviewOpens;
  std::set<std::string> m_PendingPictures;
  int m_ControlReply = -1;
  std::string m_ControlProfile, m_ControlConversation, m_ControlMessage, m_ControlKey, m_ControlError;
  bool m_ControlPending = false, m_InDeskView = false, m_InColdDeskView = false;
  bool m_DeskParked = false;
  std::string UiSnapshot() const;
  void PollUiControl();
  void BeginUiRoute();
  void FinishUiRoute(const std::string& error = {});
  std::set<std::string> m_Connected;
  std::vector<std::string> m_ChatOrder;
  std::string m_Title;
  std::string TerminalTitle(const std::string&);
  void SetTitle(const std::string&);
  std::string m_Current, m_Menu, m_Status, m_AuthOwner, m_ForwardProfile, m_ForwardChat;
  std::wstring m_Filter;
  std::vector<Option> m_Options;
  int m_Option = 0, m_MenuOffset = 0;
  std::optional<std::pair<int, int>> m_MessageMenuAnchor;
  std::vector<std::string> m_Attachments;
  std::string m_Directory;
  std::string m_UpdateTarget, m_UpdateVersion;
  int64_t m_LastUpdateCheck = 0;
  std::string m_RestartRegistration, m_RestartStateId, m_RestartDeferred;
  std::string m_DuetStateKey;
  std::string m_BackendGeneration;
  bool m_BackendChatNames = true; // the backend sends each chat's name with its details (0.1.48 or later)
  bool m_ManualRestart = false, m_RestoreBrowse = false;
  void RegisterRestart();
  void UnregisterRestart();
  void TryRestartAll();
  void UpdateAll();
  void CheckUpdate();
  void UpdatePrompt();
  ChatMessage m_ForwardMessage;
  std::wstring m_ForwardText;
  struct ReplyOriginal
  {
    bool pending = true, found = false;
    ChatMessage message;
    std::string chat, visitFrom;
  };
  std::map<std::string, ReplyOriginal> m_ReplyOriginals;
  std::string ReplyKey(const Conversation&, const ChatMessage&) const;
  const ChatMessage* LoadedReply(const Conversation&, const ChatMessage&) const;
  std::wstring ReplyExcerpt(Conversation&, const ChatMessage&);
  std::wstring ReplyContext(Conversation&);
  void VisitReply(const std::string&, const ChatMessage&);
  std::vector<Row> m_Rows;
  std::vector<Hit> m_Hits;
  std::optional<Hit> m_DraftImagePress;
  struct CopyCell
  {
    int y, x, width;
    std::string id;
    size_t start, end;
  };
  std::vector<CopyCell> m_CopyCells;
  std::map<std::string, std::wstring> m_CopyTexts;
  std::map<std::string, std::vector<bool>> m_CopyDecor;
  bool m_MouseDown = false, m_MouseDragging = false, m_HasSelection = false;
  int64_t m_MouseActivityAt = 0;
  int m_SelectionX = 0, m_SelectionY = 0, m_SelectionEndX = 0, m_SelectionEndY = 0;
  bool CellSelected(const CopyCell&) const;
  void CopySelection();
  std::unique_ptr<HarborMedia> m_Media;
  HarborDeskStrip m_DeskStrip;
  // Setting the frame dirty also marks the history rows for rebuilding. Only a keystroke that changed
  // nothing but the composer clears rows again, so typing does not re-lay-out the whole history.
  struct Dirty
  {
    bool value = true, rows = true;
    Dirty& operator=(bool v) { value = v; rows = rows || v; return *this; }
    explicit operator bool() const { return value; }
  } m_Dirty;
  int m_RowsWidth = -1;
  std::string m_RowsKey;
  uint64_t m_Requests = 0;
  bool m_UndoApplied = false;
  bool m_Running = true, m_Ready = false, m_Browse = false,
       m_Motion = true, m_KeyIsSpecial = false;
  int m_TypingPhase = -1;
  int64_t m_StatusUntil = 0, m_LastDraw = 0, m_AnimatedUntil = 0;
  int m_H = 0, m_W = 0, m_MainX = 0, m_MainW = 0, m_Top = 5, m_Bottom = 0, m_ComposerY = 0,
      m_ComposerRows = 1;
  int m_DialogY = 0, m_DialogX = 0, m_DialogW = 0, m_DialogH = 0, m_OptionY = 0, m_ComposerFirstLine = 0;
  bool m_ComposerFollowCursor = true;
  bool m_AuthSuspended = false;
  std::string Key(const std::string&, const std::string&) const;
  Conversation* Current();
  Conversation& Ensure(const std::string&, const std::string&);
  std::string Name(const std::string&, const std::string&) const;
  void Request(const std::string&, std::shared_ptr<RequestMessage>);
  void LoadState();
  bool SaveState(bool force = false);
  void ProcessEvents();
  void Event(std::shared_ptr<ServiceMessage>);
  void SortChats();
  void PublishConversationCatalogue();
  std::set<std::string> m_CatalogueReadyProfiles;
  std::string m_LastConversationCatalogue;
  std::string m_LastDuetPickerSnapshot;
  bool m_ConversationCatalogueDirty = false;
  // Each profile's Telegram folders in Telegram's order, with the chats in each, as the backend last sent them whole
  std::map<std::string, std::vector<ChatFolder>> m_ChatFolders;
  // Each forum's own topics as the backend last sent them (PCL-2436), by Key(profile, forum chat id): whether its
  // searches reached the forum's start, and the conversation ids of the account's own topics
  std::map<std::string, std::pair<bool, std::set<std::string>>> m_OwnTopics;
  void Merge(Conversation&, const std::vector<ChatMessage>&, bool outOfSequence = false);
  bool OpenChat(const std::string&);
  void Fetch(Conversation&, bool older = false, bool automatic = false);
  void Send();
  void BeginEdit(Conversation&, const std::string&);
  void EndEdit(Conversation&);
  void Select(int);
  void Latest();
  void Notify(const std::string&);
  void Draw();
  void DrawDraftImages(Conversation&, int y);
  void DrawDraftThumbnails(Conversation&, int top, int rows);
  void DrawMenu();
  void BuildRows();
  void Text(int, int, int, const std::wstring&, int color, bool bold = false);
  // Colour roles come from the terminal's theme (theme.h). The terminal's colour reports choose
  // the surfaces; focus selects the title role.
  void QueryTheme();
  void ApplyTheme();
  void ThemeReport(int code, int rgb);
  HarborTheme::Reported m_Reported{};
  HarborTheme::Surfaces m_Surfaces;
  HarborAppearance::Look m_Look; // the appearance file's settings, last good values
  HarborAppearance::Watch m_AppearanceWatch;
  std::string m_AppearanceText; // the text m_Look was last read from, so an unrelated write changes nothing
  bool WritePrivate(const std::string& path, const std::string& text);
  void StartAppearance();
  bool m_Focused = true;
  void Fill(int, int, int, int color);
  void DrawFieldEdge(int y, int x, int width, int height);
  void KeyPress(wint_t);
  void Mouse(const MEVENT& e, bool wheelDown = false, int wheelTicks = 1);
  void ReadInput();
  void Dispatch(HarborInputEvent&);
  void PreserveReadingPosition();
  void EditKey(wint_t);
  void Undo(bool redo);
  std::string DraftImageCopy(const std::string&);
  void Insert(const std::wstring&);
  void Paste(const std::wstring&);
  void ChatPicker(bool forward = false);
  void RebuildPicker(bool preserveSelection = true);
  void Commands();
  void Help();
  void About();
  void Settings();
  void AppearanceChoices(const std::string&);
  void LoadAppearance();
  bool SaveAppearance();
  int m_QuoteAppearance = 1, m_QuoteLength = 0, m_MessageAppearance = 0, m_TimestampPosition = 1, m_CommandHint = 0,
      m_SavedCommandHint = 0;
  int m_ButtonKey = 0; // the key that reaches a message's buttons: 0 Tab, 1 Ctrl+N, 2 none
  int m_ButtonEnds = 0; // 0 rounded, 1 square
  int m_MentionKey = 0; // the key that lists a group's members to mention: 0 Ctrl+P, 1 Ctrl+Y, 2 none
  static std::vector<std::string> MentionKeys();
  // Members of each group conversation (by Key), from the backend; typing @ there suggests them.
  std::map<std::string, std::vector<HarborMention::Member>> m_Members;
  // Kept when a member list arrives, so sending and the arrow keys never walk it: the name-to-id index used to
  // find mentions in a sent text, the widest entry of the popup, and a count that changes with every new list.
  std::map<std::string, std::map<std::string, std::string>> m_MemberNames;
  std::map<std::string, int> m_MemberContent;
  int m_MembersRev = 0;
  // The open suggestion list: the "@" it began at in that conversation's draft and the chosen row.
  struct MentionList
  {
    bool open = false;
    std::string key;
    size_t at = 0;
    int option = 0, offset = 0;
    std::wstring query;
    // The matches for cacheQuery over the member list of revision cacheRev, recomputed only when either changes.
    std::vector<const HarborMention::Member*> matches;
    std::wstring cacheQuery;
    std::string cacheKey;
    int cacheRev = -1;
  } m_Mention;
  void OpenMention();
  void RequestMembers(const Conversation&);
  const std::vector<const HarborMention::Member*>& MentionMatches();
  bool MentionKey(wint_t);
  void DrawMention(const std::vector<const HarborMention::Member*>&, int atY, int atX);
  // Optional Desk entries named by HARBOR_DESK_COMMANDS, each run as an argv child on this same terminal.
  std::vector<Option> DeskOptions(bool help = false);
  HarborDeskHost m_DeskHost;
  bool WarmDeskHandoff(const std::vector<std::string>& argv);
  bool DeskHandoff(const std::vector<std::string>& argv);
  void DeskFailurePause(const std::string& reason);
  void SuspendTerminal();
  void ResumeTerminal();
  void Actions(bool minimal = true, std::optional<std::pair<int, int>> anchor = {});
  void CloseMenu();
  void Choose(int, bool mouse = false);
  void FilePicker(const std::string&);
  void RebuildFiles();
  void StageImages(const std::vector<std::string>&);
  bool AttachPreview(std::vector<std::string>);
  void SendAttachments(const std::vector<std::string>&);
  void MessageClick(int x, int y);
  void OpenLink(const std::string&);
  static std::string ButtonAction(const InlineButton&);
  void PressButton(const std::string& key, const std::string& id, size_t row, size_t column);
  void ButtonAnswer(std::shared_ptr<CallbackQueryAnswerNotify>);
  // The callback button waiting for its bot's answer; drawn as pressed until then.
  struct Press
  {
    std::string key, msgId, label;
    size_t row = 0, column = 0;
  } m_Press;
  // The keyboard's place on a message's buttons; off while the draft has the keys.
  struct ButtonFocus
  {
    bool on = false;
    std::string key, msgId;
    size_t row = 0, column = 0;
  } m_ButtonFocus;
  bool ButtonKey(wint_t k);
  static std::vector<std::string> ButtonKeys();
  void SaveAttachment(const std::string&, const std::string&, const std::string&, bool openPicture = false);
  std::string SavedCopy(const Conversation&, const std::string& msgId) const; // empty once moved or deleted
  void ShowInFinder(const std::string& path);
  void OpenAttachment(const std::string&, const std::string&, const std::string&, bool preview = false);
  void OpenPicture(const std::string&, bool quickLook = false);
  void TryOpenPictures();
  void ClipboardPaste();
  HarborFormatting::Text Format(const Conversation&, const ChatMessage&, bool forceConceal = false) const;
  std::wstring Excerpt(const Conversation&, const ChatMessage&) const;
  void Remember(Conversation&);
  void Visit(std::string key, std::string id); // by value: callers pass members Visit clears
  void ReturnBack();
  void SearchPrompt();
  void RebuildSearch();
  void DropDetached(Conversation&);
  void VisitFailed(Conversation&);
  void StartSearch(const std::string& query, bool pinned);
  void SearchResults(std::shared_ptr<SearchMessagesNotify>);
  // Find in the open conversation (PCL-1969): Super-F (⌘F) opens its line at the top of the chat.
  HarborFind m_Find;
  std::map<std::string, ChatMessage> m_FindMessages; // the answer's messages, merged when a step reaches one
  void OpenFind();
  void AskFind();
  bool FindResults(std::shared_ptr<SearchMessagesNotify>);
  bool FindInput(wint_t);
  void FindStep(bool older);
  void ReactionChooser(const std::string& key, const std::string& id);
  void ReactionResults(std::shared_ptr<AvailableReactionsNotify>);
  void CopyCode(const std::wstring&);
  void CodeChooser(const std::string& key, const std::string& id);
  void LinkChooser(const std::string& key, const std::string& id);
  void Timeouts(int64_t now);
  Pending m_Search, m_Reactions;
  int64_t m_Token = 0;
};

// protocol.h
//
// Copyright (c) 2020-2026 Kristofer Berggren
// All rights reserved.
//
// nchat is distributed under the MIT license, see LICENSE for details.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

class RequestMessage;
class ServiceMessage;

// Protocol interface
enum ProtocolFeature
{
  FeatureNone = 0,
  FeatureAutoGetChatsOnLogin = (1 << 0),
  FeatureTypingTimeout = (1 << 1),
  FeatureEditMessagesWithinTwoDays = (1 << 2),
  FeatureEditMessagesWithinFifteenMins = (1 << 3),
  FeatureLimitedReactions = (1 << 4),
  FeatureMarkReadEveryView = (1 << 5),
  FeatureAutoGetContactsOnLogin = (1 << 6),
  FeaturePinChat = (1 << 7),
  FeatureArchiveChat = (1 << 8),
  FeaturePinMessage = (1 << 9),
  FeaturePresenceRequiresOnline = (1 << 10),
};

class Protocol
{
public:
  Protocol()
  {
  }

  virtual ~Protocol()
  {
  }

  virtual std::string GetProfileId() const = 0;
  virtual std::string GetProfileDisplayName() const = 0;
  virtual bool HasFeature(ProtocolFeature p_ProtocolFeature) const = 0;
  virtual bool IsGroupChat(const std::string& p_ChatId) const = 0;
  virtual std::string GetSelfId() const = 0;

  virtual bool SetupProfile(const std::string& p_ProfilesDir, std::string& p_ProfileId) = 0;
  virtual bool LoadProfile(const std::string& p_ProfilesDir, const std::string& p_ProfileId) = 0;
  virtual bool CloseProfile() = 0;

  virtual bool Login() = 0;
  virtual bool Logout() = 0;

  virtual void SendRequest(std::shared_ptr<RequestMessage> p_Request) = 0;
  virtual void SetMessageHandler(const std::function<void(std::shared_ptr<ServiceMessage>)>& p_MessageHandler) = 0;
};

// Request and notify message types
enum MessageType
{
  UnknownType = 0,
  // Request messages
  RequestMessageType,
  GetContactsRequestType,
  GetChatsRequestType,
  GetStatusRequestType,
  GetMessageRequestType,
  GetMessagesRequestType,
  SendMessageRequestType,
  EditMessageRequestType,
  DeferNotifyRequestType,
  DeferGetChatDetailsRequestType,
  DeferGetUserDetailsRequestType,
  DownloadFileRequestType,
  DeferDownloadFileRequestType,
  MarkMessageReadRequestType,
  DeleteMessageRequestType,
  DeleteChatRequestType,
  ArchiveChatRequestType,
  PinChatRequestType,
  PinMessageRequestType,
  SendTypingRequestType,
  SetStatusRequestType,
  CreateChatRequestType,
  SetCurrentChatRequestType,
  DeferGetSponsoredMessagesRequestType,
  GetAvailableReactionsRequestType,
  SendReactionRequestType,
  GetUnreadReactionsRequestType,
  ReinitRequestType,
  FindMessageRequestType,
  GetGroupMembersRequestType,
  // Service messages
  ServiceMessageType,
  NewContactsNotifyType,
  NewChatsNotifyType,
  NewMessagesNotifyType,
  SendMessageNotifyType,
  ConnectNotifyType,
  MarkMessageReadNotifyType,
  DeleteMessageNotifyType,
  SendTypingNotifyType,
  SetStatusNotifyType,
  CreateChatNotifyType,
  ReceiveTypingNotifyType,
  ReceiveStatusNotifyType,
  NewMessageStatusNotifyType,
  NewMessageIsPinnedNotifyType,
  NewMessageFileNotifyType,
  DeleteChatNotifyType,
  UpdateMuteNotifyType,
  ProtocolUiControlNotifyType,
  RequestAppExitNotifyType,
  NewMessageReactionsNotifyType,
  AvailableReactionsNotifyType,
  FindMessageNotifyType,
  UpdatePinNotifyType,
  NewGroupMembersNotifyType,
  UpdateArchivedNotifyType,
  MoveChatNotifyType,
  // Appended so existing numeric values stay unchanged
  SearchMessagesRequestType,
  SearchMessagesNotifyType,
  ResolveTelegramLinkRequestType,
  ResolveTelegramLinkNotifyType,
  SendCallbackQueryRequestType,
  CallbackQueryAnswerNotifyType,
  MessageKeyboardNotifyType,
  PersonChatNotifyType,
  ForumTopicStateNotifyType,
  ChatFoldersNotifyType,
  ForumOwnTopicsNotifyType,
  ConversationCountsNotifyType,
  ChatListAnsweredNotifyType,
};

struct ContactInfo
{
  std::string id;
  std::string name;
  std::string phone; // without leading '+' prefix (added by UI layer)
  bool isSelf = false;
  bool isAlias = false; // only used by wmchat
};

struct ChatInfo
{
  std::string id;
  bool isUnread = false;
  bool isUnreadMention = false; // only required for tgchat
  bool isMuted = false;
  bool isPinned = false;
  bool isArchived = false;
  int64_t lastMessageTime = -1;
  int64_t actualLastMessageTime = -1; // display timestamp, independent of pin order
  std::string lastMessageText; // optional picker preview, refreshed by backend
  bool lastMessageNative = false; // lastMessageText came from native text and is shown literally
};

enum FileStatus
{
  FileStatusNone = -1,
  FileStatusNotDownloaded = 0,
  FileStatusDownloaded = 1,
  FileStatusDownloading = 2,
  FileStatusDownloadFailed = 3,
};

struct FileInfo
{
  FileStatus fileStatus = FileStatusNone;
  std::string fileId;
  std::string filePath;
  std::string fileType;
};

// ensure CacheUtil and Serialization are up-to-date after modifying Reactions
static const std::string s_ReactionsSelfId = "You";
struct Reactions
{
  bool needConsolidationWithCache = false; // true = need consolidation with cache before usage
  bool updateCountBasedOnSender = false; // true = need to update emojiCount based on senderEmoji
  bool replaceCount = false; // true = replace emoji counts
  std::map<std::string, std::string> senderEmojis;
  std::map<std::string, size_t> emojiCounts;

  bool operator==(const Reactions& p_Other) const
  {
    if (senderEmojis != p_Other.senderEmojis) return false;

    if (emojiCounts != p_Other.emojiCounts) return false;

    return true;
  }

  bool operator!=(const Reactions& p_Other) const
  {
    return (*this == p_Other);
  }
};

// One Telegram inline keyboard button (a message's reply markup). data is the callback payload
// for Callback, the address for Url, LoginUrl and WebApp, the text for CopyText and the query for
// SwitchInline; other kinds carry none.
enum InlineButtonKind
{
  InlineButtonCallback = 0,
  InlineButtonUrl,
  InlineButtonLoginUrl,
  InlineButtonWebApp,
  InlineButtonCallbackWithPassword,
  InlineButtonCallbackGame,
  InlineButtonSwitchInline,
  InlineButtonBuy,
  InlineButtonUser,
  InlineButtonCopyText,
  InlineButtonDisabled,
  InlineButtonOther,
};

struct InlineButton
{
  std::string text;
  int kind = InlineButtonOther;
  std::string data;
  bool operator==(const InlineButton& o) const { return text == o.text && kind == o.kind && data == o.data; }
};

using InlineKeyboard = std::vector<std::vector<InlineButton>>;

struct ChatMessage
{
  std::string id;
  std::string senderId;
  std::string text;
  std::string quotedId;
  std::string quotedText;
  std::string quotedSender;
  std::string quotedChatId; // empty: legacy same-conversation reply; "?": unknown Telegram chat
  std::string quotedSenderName; // origin name when no public sender identity exists
  std::string quotedRichText; // native quote entities, including spoilers
  std::string fileInfo;
  std::string richText; // optional native text + formatting ranges, see richtext.h; db cached
  std::string link; // only required for tgchat, sponsored msg, not db cached
  std::map<std::string, std::string> mentions; // displayName -> userId, not db cached
  Reactions reactions;
  int64_t timeSent = -1;
  bool isOutgoing = true;
  bool isRead = false;
  bool isEdited = false;
  bool isDeleted = false;
  bool isPinned = false;
  bool hasMention = false; // only required for tgchat, not db cached
  // Telegram inline buttons, rows of columns; not db cached. The Harbor session wire carries them in
  // a MessageKeyboardNotify after the message itself, so older session backends stay compatible.
  InlineKeyboard inlineKeyboard;
};

enum DownloadFileAction
{
  DownloadFileActionNone = 0,
  DownloadFileActionOpen = 1,
  DownloadFileActionSave = 2,
};

// Request messages
class RequestMessage
{
public:
  virtual ~RequestMessage() { }
  virtual MessageType GetMessageType() const { return RequestMessageType; }
  // Opaque requester identity, set only by a shared Harbor session backend.
  // Request-scoped replies echo it; zero means untagged / broadcast.
  uint64_t requestId = 0;
};

class GetContactsRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return GetContactsRequestType; }
};

class GetChatsRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return GetChatsRequestType; }
  bool includeForumTopics = false; // opt-in: expose forum topics as separate conversation IDs
  std::unordered_set<std::string> chatIds; // optionally fetch only specified chats
};

class GetStatusRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return GetStatusRequestType; }
  std::string userId;
};

class GetMessageRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return GetMessageRequestType; }
  std::string chatId;
  std::string msgId;
  bool cached = true; // try cache before fetch
  bool replyPreview = false; // exact read; return separately from visible history
};

class GetMessagesRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return GetMessagesRequestType; }
  std::string chatId;
  std::string fromMsgId;
  int32_t limit;
};

class SendMessageRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return SendMessageRequestType; }
  std::string chatId;
  ChatMessage chatMessage;
};

class EditMessageRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return EditMessageRequestType; }
  std::string chatId;
  std::string msgId;
  ChatMessage chatMessage;
};

class MarkMessageReadRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return MarkMessageReadRequestType; }
  std::string chatId;
  std::string senderId; // only required for wmchat
  std::string msgId;
  bool readAllReactions = false;
};

class DeleteMessageRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return DeleteMessageRequestType; }
  std::string chatId;
  std::string senderId; // only required for wmchat
  std::string msgId;
};

class DeleteChatRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return DeleteChatRequestType; }
  std::string chatId;
};

class ArchiveChatRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return ArchiveChatRequestType; }
  std::string chatId;
  bool isArchived = false;
};

class PinChatRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return PinChatRequestType; }
  std::string chatId;
  bool isPinned = false;
};

class PinMessageRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return PinMessageRequestType; }
  std::string chatId;
  std::string senderId; // only required for wmchat
  std::string msgId;
  bool isPinned = false;
};

class SendTypingRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return SendTypingRequestType; }
  std::string chatId;
  bool isTyping = false;
};

class SetStatusRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return SetStatusRequestType; }
  bool isOnline = false;
};

class CreateChatRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return CreateChatRequestType; }
  std::string userId;
};

class DeferNotifyRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return DeferNotifyRequestType; }
  std::shared_ptr<ServiceMessage> serviceMessage;
};

class DeferGetChatDetailsRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return DeferGetChatDetailsRequestType; }
  std::vector<std::string> chatIds;
  bool isGetTypeOnly = false;
  bool wholeList = false; // the window's whole chat list, answered by ChatListAnsweredNotify (PCL-2294)
};

class DeferGetUserDetailsRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return DeferGetUserDetailsRequestType; }
  std::vector<std::string> userIds;
};

class DownloadFileRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return DownloadFileRequestType; }
  std::string chatId;
  std::string msgId;
  std::string fileId;
  DownloadFileAction downloadFileAction = DownloadFileActionNone;
};

class DeferDownloadFileRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return DeferDownloadFileRequestType; }
  std::string chatId;
  std::string msgId;
  std::string fileId;
  std::string downloadId;
  DownloadFileAction downloadFileAction = DownloadFileActionNone;
};

class SetCurrentChatRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return SetCurrentChatRequestType; }
  std::string chatId;
};

class DeferGetSponsoredMessagesRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return DeferGetSponsoredMessagesRequestType; }
  std::string chatId;
};

class GetAvailableReactionsRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return GetAvailableReactionsRequestType; }
  std::string chatId;
  std::string msgId;
};

class SendReactionRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return SendReactionRequestType; }
  std::string chatId;
  std::string senderId; // only required for wmchat
  std::string msgId;
  std::string emoji;
  std::string prevEmoji; // only required for tgchat, to clear reaction
};

class GetUnreadReactionsRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return GetUnreadReactionsRequestType; }
  std::string chatId;
};

class ReinitRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return ReinitRequestType; }
};

class FindMessageRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return FindMessageRequestType; }
  std::string chatId;
  std::string fromMsgId;
  std::string lastMsgId;
  std::string findText;
  std::string findMsgId;
  bool findPinned = false;
};

// Server-side search of one conversation (a forum topic when chatId names one). Unlike
// FindMessageRequest, which only consults the local cache, a successful reply covers the
// conversation's full history as the server reports it.
class SearchMessagesRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return SearchMessagesRequestType; }
  std::string chatId;
  std::string query;
  bool pinned = false; // pinned messages instead of a text query
  int32_t limit = 50;
  int64_t token = 0; // echoed in the notify so the requester can discard stale replies
};

class GetGroupMembersRequest : public RequestMessage
{
public:
  virtual MessageType GetMessageType() const { return GetGroupMembersRequestType; }
  std::string chatId;
};

// Presses a callback button: Telegram sends the callback query to the message's bot and returns
// the bot's answer as a CallbackQueryAnswerNotify for this request.
class SendCallbackQueryRequest : public RequestMessage
{
public:
  MessageType GetMessageType() const override { return SendCallbackQueryRequestType; }
  std::string chatId;
  std::string msgId;
  std::string data;
};

// Service messages
class ServiceMessage
{
public:
  explicit ServiceMessage(const std::string& p_ProfileId)
    : profileId(p_ProfileId) { }
  virtual ~ServiceMessage() { }
  virtual MessageType GetMessageType() const { return ServiceMessageType; }
  uint64_t requestId = 0;
  std::string profileId;
};

class NewContactsNotify : public ServiceMessage
{
public:
  explicit NewContactsNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return NewContactsNotifyType; }
  bool fullSync = false;
  std::vector<ContactInfo> contactInfos;
};

class NewChatsNotify : public ServiceMessage
{
public:
  explicit NewChatsNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return NewChatsNotifyType; }
  bool success = false;
  std::vector<ChatInfo> chatInfos;
};

class NewMessagesNotify : public ServiceMessage
{
public:
  explicit NewMessagesNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return NewMessagesNotifyType; }
  bool success = false;
  std::string chatId;
  std::vector<ChatMessage> chatMessages;
  std::string fromMsgId;
  std::string previewMsgId; // identifies an exact reply-preview response, including failure
  bool cached = false;
  bool sequence = false;
};

class SendMessageNotify : public ServiceMessage
{
public:
  explicit SendMessageNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return SendMessageNotifyType; }
  bool success = false;
  bool pending = false; // accepted locally; a final success/failure is still owed
  std::string chatId;
  ChatMessage chatMessage;
};

class ConnectNotify : public ServiceMessage
{
public:
  explicit ConnectNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return ConnectNotifyType; }
  bool success = false;
};

class MarkMessageReadNotify : public ServiceMessage
{
public:
  explicit MarkMessageReadNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return MarkMessageReadNotifyType; }
  bool success = false;
  std::string chatId;
  std::string msgId;
};

class DeleteMessageNotify : public ServiceMessage
{
public:
  explicit DeleteMessageNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return DeleteMessageNotifyType; }
  bool success = false;
  std::string chatId;
  std::string msgId;
  bool isOutgoing = false; // true if local user issued the deletion
};

class SendTypingNotify : public ServiceMessage
{
public:
  explicit SendTypingNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return SendTypingNotifyType; }
  bool success = false;
  std::string chatId;
  bool isTyping;
};

class SetStatusNotify : public ServiceMessage
{
public:
  explicit SetStatusNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return SetStatusNotifyType; }
  bool success = false;
  bool isOnline;
};

class CreateChatNotify : public ServiceMessage
{
public:
  explicit CreateChatNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return CreateChatNotifyType; }
  bool success = false;
  ChatInfo chatInfo;
};

class ReceiveTypingNotify : public ServiceMessage
{
public:
  explicit ReceiveTypingNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return ReceiveTypingNotifyType; }
  std::string chatId;
  std::string userId;
  bool isTyping = false;
};

enum TimeSeen
{
  TimeSeenNone = -1, // away, offline, seen recently
  TimeSeenReserved = 0, // not used
  TimeSeenLastMonth = 1, // seen last month
  TimeSeenLastWeek = 2, // seen last week
};

class ReceiveStatusNotify : public ServiceMessage
{
public:
  explicit ReceiveStatusNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return ReceiveStatusNotifyType; }
  std::string userId;
  bool isOnline = false;
  int64_t timeSeen = -1;
};

class NewMessageStatusNotify : public ServiceMessage
{
public:
  explicit NewMessageStatusNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return NewMessageStatusNotifyType; }
  std::string chatId;
  std::string msgId;
  bool isRead = false;
};

class NewMessageIsPinnedNotify : public ServiceMessage
{
public:
  explicit NewMessageIsPinnedNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return NewMessageIsPinnedNotifyType; }
  std::string chatId;
  std::string msgId;
  bool isPinned = false;
};

class NewMessageFileNotify : public ServiceMessage
{
public:
  explicit NewMessageFileNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return NewMessageFileNotifyType; }
  std::string chatId;
  std::string msgId;
  std::string fileInfo;
  DownloadFileAction downloadFileAction;
};

class DeleteChatNotify : public ServiceMessage
{
public:
  explicit DeleteChatNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return DeleteChatNotifyType; }
  bool success = false;
  std::string chatId;
};

class MoveChatNotify : public ServiceMessage
{
public:
  explicit MoveChatNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return MoveChatNotifyType; }
  std::string chatId;
  std::string newChatId;
};

class UpdateMuteNotify : public ServiceMessage
{
public:
  explicit UpdateMuteNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return UpdateMuteNotifyType; }
  bool success = false;
  std::string chatId;
  bool isMuted = false;
};

class ProtocolUiControlNotify : public ServiceMessage
{
public:
  explicit ProtocolUiControlNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return ProtocolUiControlNotifyType; }
  bool isTakeControl = false;
  bool cancelled = false; // terminal owner/session ended; do not retry a native prompt
  bool cancellable = false; // shared backend owns cancellation of existing native input
};

class RequestAppExitNotify : public ServiceMessage
{
public:
  explicit RequestAppExitNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return RequestAppExitNotifyType; }
};

class NewMessageReactionsNotify : public ServiceMessage
{
public:
  explicit NewMessageReactionsNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return NewMessageReactionsNotifyType; }
  std::string chatId;
  std::string msgId;
  Reactions reactions;
};

class AvailableReactionsNotify : public ServiceMessage
{
public:
  explicit AvailableReactionsNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return AvailableReactionsNotifyType; }
  std::string chatId;
  std::string msgId;
  std::set<std::string> emojis;
  bool success = true; // false: the protocol could not list reactions for this message
};

class FindMessageNotify : public ServiceMessage
{
public:
  explicit FindMessageNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return FindMessageNotifyType; }
  bool success = false;
  std::string chatId;
  std::string msgId;
};

class SearchMessagesNotify : public ServiceMessage
{
public:
  explicit SearchMessagesNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return SearchMessagesNotifyType; }
  bool success = false; // false: search failed; an empty successful result means no matches
  std::string error;
  std::string chatId;
  std::string query;
  bool pinned = false;
  int64_t token = 0;
  int32_t totalCount = -1; // server-reported total, -1 when unknown
  std::vector<ChatMessage> chatMessages; // newest first
};

class UpdatePinNotify : public ServiceMessage
{
public:
  explicit UpdatePinNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return UpdatePinNotifyType; }
  bool success = false;
  std::string chatId;
  bool isPinned = false;
  int64_t timePinned = -1;
};

class NewGroupMembersNotify : public ServiceMessage
{
public:
  explicit NewGroupMembersNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return NewGroupMembersNotifyType; }
  std::string chatId;
  std::vector<ContactInfo> contactInfos;
  std::map<std::string, std::string> usernames; // userId -> active Telegram username, when the member has one
};

// A chat that is one-to-one with a person, so not a bot, a group or Saved Messages (Duet's Hide Personal Chats).
// The Telegram backend sends it after the chat's NewChatsNotify.
class PersonChatNotify : public ServiceMessage
{
public:
  explicit PersonChatNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return PersonChatNotifyType; }
  std::string chatId;
};

// Whether each forum topic in one fetched page is closed in Telegram (TDLib's forumTopicInfo.is_closed), for every
// topic, open or closed, so a reopened topic is told too. The Telegram backend sends it after the page's NewChatsNotify,
// with that notify's requestId. The key is the topic's conversation id.
class ForumTopicStateNotify : public ServiceMessage
{
public:
  explicit ForumTopicStateNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return ForumTopicStateNotifyType; }
  std::map<std::string, bool> closed;
};

// One of the account's Telegram folders: its number, its name and the chats TDLib lists in it.
struct ChatFolder
{
  int32_t id = 0;
  std::string name;
  std::vector<std::string> chatIds;
};

// The account's Telegram folders in Telegram's order, whole (Duet's Show Chats From). The Telegram backend sends it
// when a folder or a folder's chats change, and to a window that asks for its chats.
class ChatFoldersNotify : public ServiceMessage
{
public:
  explicit ChatFoldersNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return ChatFoldersNotifyType; }
  std::vector<ChatFolder> folders;
};

// Which topics of one forum are the account's own (PCL-2436): it wrote there, or a message there tags it or replies to
// it. `complete` says the backend's searches have reached the start of the forum's history, so a topic not in
// `topicIds` is not the account's; until then a topic not in it is not known. The Telegram backend sends it when the
// forum's record changes, and once per read of the forum's topics, with the first page's requestId. The forum is its chat
// id; each topic is its conversation id.
class ForumOwnTopicsNotify : public ServiceMessage
{
public:
  explicit ForumOwnTopicsNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return ForumOwnTopicsNotifyType; }
  std::string chatId;
  bool complete = false;
  std::vector<std::string> topicIds;
};

// What Telegram counts for one conversation, a chat or a forum topic (PCL-2294): its unread messages, its unread
// mentions (Telegram counts a reply to the account's message as a mention), whether it is muted, its own setting or,
// when it uses the default, Telegram's default for its kind of chat or, for a topic, its forum's, and the preview of its
// newest unread mention or reply, empty while that is not known.
struct ConversationCounts
{
  std::string id;
  int32_t unread = 0;
  int32_t mentions = 0;
  bool muted = false;
  std::string reply;
  bool replyNative = false; // reply came from native text and is shown literally
};

// The Telegram backend sends it with each chat's details and each page of a forum's topics, to the window that asked
// unless a count changed, and to every window when Telegram reports a change or the newest unread mention's search
// returns.
class ConversationCountsNotify : public ServiceMessage
{
public:
  explicit ConversationCountsNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return ConversationCountsNotifyType; }
  std::vector<ConversationCounts> counts;
};

// The Telegram backend sends it once to the window that asked for its whole chat list, when it has answered that
// request: every chat's details and every page of each forum's topics, a page that failed included (PCL-2294).
class ChatListAnsweredNotify : public ServiceMessage
{
public:
  explicit ChatListAnsweredNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return ChatListAnsweredNotifyType; }
};

class UpdateArchivedNotify : public ServiceMessage
{
public:
  explicit UpdateArchivedNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  virtual MessageType GetMessageType() const { return UpdateArchivedNotifyType; }
  bool success = false;
  std::string chatId;
  bool isArchived = false;
};

class ResolveTelegramLinkRequest : public RequestMessage
{
public:
  MessageType GetMessageType() const override { return ResolveTelegramLinkRequestType; }
  std::string url, username;
};
class ResolveTelegramLinkNotify : public ServiceMessage
{
public:
  explicit ResolveTelegramLinkNotify(const std::string& profile) : ServiceMessage(profile) {}
  MessageType GetMessageType() const override { return ResolveTelegramLinkNotifyType; }
  bool success = false;
  std::string chat, topic, message, error;
};

class CallbackQueryAnswerNotify : public ServiceMessage
{
public:
  explicit CallbackQueryAnswerNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  MessageType GetMessageType() const override { return CallbackQueryAnswerNotifyType; }
  std::string chatId;
  std::string msgId;
  bool success = false;
  std::string text; // the bot's answer, shown briefly; may be empty
  bool showAlert = false;
  std::string url;
  std::string error;
};

// The inline keyboards of messages just sent in a NewMessagesNotify, sent after it on the Harbor
// session wire. A message absent here has none.
class MessageKeyboardNotify : public ServiceMessage
{
public:
  explicit MessageKeyboardNotify(const std::string& p_ProfileId)
    : ServiceMessage(p_ProfileId) { }
  MessageType GetMessageType() const override { return MessageKeyboardNotifyType; }
  std::string chatId;
  std::vector<std::pair<std::string, InlineKeyboard>> keyboards;
};

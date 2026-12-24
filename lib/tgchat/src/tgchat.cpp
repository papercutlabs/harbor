// tgchat.cpp
//
// Copyright (c) 2020-2026 Kristofer Berggren
// All rights reserved.
//
// nchat is distributed under the MIT license, see LICENSE for details.

#include "tgchat.h"
#include "forumutil.h"
#include "richtextutil.h"
#include "replyutil.h"
#include "photoutil.h"
#include "viewchats.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <ctime>
#include <deque>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <td/telegram/Client.h>
#include <td/telegram/Log.h>
#include <td/telegram/td_api.h>
#include <td/telegram/td_api.hpp>

#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>

#include <td/telegram/Client.h>

#include "appconfig.h"
#include "apputil.h"
#include "setuputil.h"
#include "cacheutil.h"
#include "config.h"
#include "fileutil.h"
#include "log.h"
#include "messagecache.h"
#include "protocolutil.h"
#include "qrutil.h"
#include "status.h"
#include "strutil.h"
#include "timeutil.h"

// TDLib's history view (consulted on startup) has the message erased, so the
// modified copy becomes an orphan that's either invisible after restart or
// resurfaces inconsistently during scrollback. Only MessageDeleteErase is
// supported for Telegram for now.
// #define CUSTOM_MESSAGE_DELETE_SUPPORT

// For development testing of sponsored messages only
// #define SIMULATED_SPONSORED_MESSAGES

static const int s_TdlibDate = 20261021;

// PCL-2436's proof switch: 1 only in the build of the proof's test copy. It writes the proof log, own-topics-proof.log in
// the profile folder, and runs own topics on any account. Released builds carry neither.
#define HARBOR_OWN_TOPICS_PROOF 0
// A proof log line, built only with the switch on: with it off the compiler drops the line and everything it builds.
#define OWN_PROOF(line) do { if (HARBOR_OWN_TOPICS_PROOF) OwnProof(line); } while (0)
static constexpr int32_t s_OwnPage = 100; // messages per own-topics search page
// The one account own topics are on for (PCL-2436, plan choice 7, branch 2): Teren's Telegram account, the same id as the
// phone's OWN_TOPICS_ON_BY_DEFAULT_FOR. Off on every other account, Amelia's included, until Amelia says yes. Amelia is
// asked once, through Donna, Amelia's door, because what Amelia's own chat list shows is Amelia's own direction and only
// Teren asked for this (design principle 13, reason 3). Off, Harbor searches nothing, marks nothing, writes no
// own-topics.tsv and publishes no own topics, so Duet lists every topic, as with Harbor 0.1.46. The proof build runs it on
// any account.
static constexpr int64_t s_OwnTopicsAccount = 276672685;

using TelegramForum::ChatNumber;
using TelegramForum::TopicNumber;
using TelegramForum::ConversationId;

namespace detail
{
  template<class... Fs>
  struct overload;

  template<class F>
  struct overload<F>: public F
  {
    explicit overload(F f)
      : F(f)
    {
    }
  };

  template<class F, class... Fs>
  struct overload<F, Fs...>: public overload<F>
    , overload<Fs...>
  {
    overload(F f, Fs... fs)
      : overload<F>(f), overload<Fs...>(fs...)
    {
    }

    using overload<F>::operator();
    using overload<Fs...>::operator();
  };
}

template<class... F>
auto overloaded(F... f)
{
  return detail::overload<F...>(f...);
}


class TgChat::Impl
{
public:
  Impl()
  {
    m_ProfileId = TgChat::GetName();
    m_RunStart = std::time(nullptr);
  }

  virtual ~Impl()
  {
  }

  std::string GetProfileId() const;
  std::string GetProfileDisplayName() const;
  bool HasFeature(ProtocolFeature p_ProtocolFeature) const;
  std::string GetSelfId() const;

  bool SetupProfile(const std::string& p_ProfilesDir, std::string& p_ProfileId);
  bool LoadProfile(const std::string& p_ProfilesDir, const std::string& p_ProfileId);
  bool CloseProfile();

  bool Login();
  bool Logout();

  void Process();

  void SendRequest(std::shared_ptr<RequestMessage> p_RequestMessage);
  void SetMessageHandler(const std::function<void(std::shared_ptr<ServiceMessage>)>& p_MessageHandler);

private:
  std::string m_ProfileId;
  std::string m_ProfileDir;
  std::function<void(std::shared_ptr<ServiceMessage>)> m_MessageHandler;

  std::set<int64_t> m_ForumSupergroups;
  std::map<int64_t, int64_t> m_SupergroupChats;
  bool m_IncludeForumTopics = false;
  std::set<std::pair<int64_t, uint64_t>> m_TopicsFetching;
  std::map<std::pair<int64_t, uint64_t>, std::set<std::tuple<int32_t, int64_t, int32_t>>> m_TopicOffsets;
  // p_Answered runs once, when the forum's last page has been answered, or the read of its pages ends otherwise (PCL-2294).
  void FetchForumTopics(int64_t chat, std::string title, int32_t date = 0, int64_t message = 0, int32_t topic = 0,
                        uint64_t requestId = 0, std::function<void()> p_Answered = nullptr);
  // PCL-2436: which forum topics are the account's own, for Duet's ⌘K. A topic is when the account wrote there (a
  // message that is not a service message) or a message there tags it or replies to it. Two Telegram searches per forum
  // find them, the account's own messages and the messages that mention it, paged from the newest message to the start
  // of the forum's history; the record is kept in the profile folder, so a restart costs nothing. While the backend
  // runs, each new message and each topic's unread mention count mark a topic with no search. When the backend starts,
  // and when the connection is ready again after it was lost, a search runs once more for a forum whose newest message
  // is newer than it was when that search's last pass began; it stops at the first message it already covered. Each
  // search covers only up to the newest message it returned, never the forum's newest: Telegram's search returns a new
  // message only after a delay, so a message inside that delay is looked for again at the first check after the forum
  // gets any newer message (PCL-2436 comments bed28c2c and e72c6d61). One search is in flight at a time, for the whole
  // account. A failed or refused page leaves the forum's progress where it
  // stopped, for the next start or reconnect. Response thread only, after LoadProfile.
  struct OwnForum
  {
    std::set<int32_t> mine;
    bool complete = false; // both searches reached the start of the forum's history once
    // Per search (0 the account's messages, 1 the messages that mention it): the newest message it has returned. Every
    // message of that search up to this one has been seen; 0 when it has returned nothing, so it searches the whole
    // history again, one empty page for a forum where the account never wrote.
    int64_t covered[2] = {0, 0};
    // Per search: the forum's newest message when its last completed pass began. The search runs again only once the
    // forum's newest is newer than this, so a forum with no new message costs nothing.
    int64_t seen[2] = {0, 0};
    // A pass under way, in memory only, so a pass cut off by a restart begins again (PCL-2436 change round 3, C15): the
    // search, the forum's newest message when this search began (its seen becomes this when it ends), the newest message
    // this search has returned in this pass (its covered becomes this), where it stops (its covered when it began; 0 for
    // the whole history, always until the forum is complete) and where its next page starts (0: newest).
    bool passing = false;
    int64_t start = 0, top = 0, floor = 0, from = 0;
    // A catch-up's first request asks only for the messages above where it stops (TDLib's search takes no lower bound,
    // so it asks from that message with a negative offset). When that answer is full there may be more, and the search
    // pages from the newest message down to where it stops instead.
    bool paged = false;
    int32_t kind = 0;
    int32_t pages = 0, found = 0; // this search's pages and messages so far in this run, for the proof log
  };
  std::map<int64_t, OwnForum> m_OwnForums;
  std::map<int64_t, int64_t> m_ForumNewest; // forum -> its newest message id this backend has seen
  std::set<int64_t> m_OwnStarted; // forums checked at this run's start, after their topics were first read
  // The account's one queue of these searches, one in flight at a time: by (forum, OwnPassJob)
  // a forum's own-topics pass, and by (chat, topic) the search for a conversation's newest unread mention (PCL-2294;
  // topic 0 for a chat that is not a forum topic).
  static constexpr int32_t OwnPassJob = -1;
  std::deque<std::pair<int64_t, int32_t>> m_OwnQueue;
  std::set<std::pair<int64_t, int32_t>> m_OwnQueued;
  bool m_OwnInFlight = false;
  bool m_OwnReady = false; // Telegram's connection is ready
  bool m_OwnWasReady = false;
  bool m_OwnLost = false; // the connection was lost since it was last ready
  std::string OwnPath() const { return m_ProfileDir + "/own-topics.tsv"; }
  void OwnLoad();
  void OwnSave();
  bool OwnNeeds(int64_t chat, int32_t kind);
  void OwnBegin(int64_t chat, int32_t kind);
  void OwnCheck(int64_t chat);
  void OwnPump();
  void OwnPage(int64_t chat);
  bool OwnAdd(int64_t chat, int32_t topic, const char* why);
  void OwnMark(int64_t chat, int32_t topic, const char* why);
  void OwnFromMessage(const td::td_api::message& message);
  void OwnNotify(int64_t chat, uint64_t requestId);
  void OwnProof(const std::string& line);
  // Whether own topics run for the signed-in account; until getMe answers it is not known, and they do not run.
  bool OwnOn() const { return HARBOR_OWN_TOPICS_PROOF || m_SelfUserId == s_OwnTopicsAccount; }
  // PCL-2294: what Telegram counts for each conversation, for Duet's Waiting on you, by (chat, topic), topic 0 for a
  // chat. A conversation is `known` once its chat's details or a page of its forum's topics gave its counts, and only
  // then is it sent. Kept current from Telegram's updates; a topic's unread count, which its update lacks, is asked with
  // getForumTopic when its read mark moves. The newest unread mention's preview is searched once each time the mention
  // count changes, through the own-topics queue; a failed search leaves it empty, with no retry. Response thread only.
  struct Counts
  {
    bool known = false;
    int32_t unread = 0, mentions = 0;
    bool useDefaultMute = false;
    int32_t muteFor = 0;
    int32_t scope = -1; // a chat's Telegram notification scope: 0 private and secret, 1 groups, 2 channels; -1 not known
    int64_t readInbox = 0; // a topic's last read incoming message, to tell a read from its other updates
    std::string reply; // preview of the newest unread mention or reply; empty while not known
    bool replyNative = false;
    bool replyWanted = false; // its search is queued and has not answered
    uint32_t replySeq = 0; // moved at each change of the mention count, so an older search's answer is dropped
    bool sentMuted = false; // the mute last sent, to tell whether a forum's or a scope's change moved it
    bool forum = false; // a forum, whose own row Duet leaves out beside its topics, so its own newest mention is not searched
  };
  std::map<std::pair<int64_t, int32_t>, Counts> m_Counts;
  bool m_ScopeMuted[3] = {false, false, false}; // Telegram's default mute per scope, read at start and kept from updates
  void CountSettings(Counts& counts, const td::td_api::chatNotificationSettings* settings);
  bool CountRead(int64_t chat, int32_t topic, int32_t unread, int32_t mentions, const td::td_api::chatNotificationSettings* settings);
  bool CountMentions(int64_t chat, int32_t topic, int32_t mentions, bool first = false);
  bool CountMuted(int64_t chat, int32_t topic);
  ConversationCounts CountEntry(int64_t chat, int32_t topic);
  void CountSend(int64_t chat, int32_t topic, uint64_t requestId);
  void CountMuteChanged(int64_t chat);
  void CountScopeMuted(int32_t scope, bool muted);
  bool CountReplyPage(int64_t chat, int32_t topic);
  void CountChatMentions(int64_t chat, int32_t mentions);
  void CountTopicRead(int64_t chat, int32_t topic);
  std::string MessageChatId(const td::td_api::message& message);
  std::map<std::pair<std::string, std::string>, std::string> m_MessageTopics;
  template<class T> void TopicUpdate(std::shared_ptr<ServiceMessage> event)
  {
    if (!m_IncludeForumTopics) return;
    auto original = std::static_pointer_cast<T>(event);
    if (original->chatId.find('#') != std::string::npos) return;
    auto route = m_MessageTopics.find({original->chatId, original->msgId});
    if (route == m_MessageTopics.end()) return;
    auto copy = std::make_shared<T>(*original);
    copy->chatId = route->second;
    CallMessageHandler(copy);
  }
  bool m_Running = false;
  std::thread m_Thread;
  std::deque<std::shared_ptr<RequestMessage>> m_RequestsQueue;
  std::mutex m_ProcessMutex;
  std::condition_variable m_ProcessCondVar;

private:
  enum ChatType
  {
    ChatPrivate = 0,
    ChatBasicGroup,
    ChatSuperGroup,
    ChatSuperGroupChannel,
    ChatSecret,
  };

  enum AuthInputType
  {
    AuthInputNone = 0,
    AuthInputCode,
    AuthInputPassword,
    AuthInputRegistration,
    AuthInputSessionClosed,
  };

  void StartAuthInput(AuthInputType p_Type);
  void StopAuthInput();
  void AuthInputLoop();

  std::thread m_AuthInputThread;
  std::atomic<bool> m_AuthInputCancellable{ false };
  std::mutex m_AuthInputMutex;
  std::condition_variable m_AuthInputCondVar;
  AuthInputType m_AuthInputType = AuthInputNone;
  std::uint64_t m_AuthInputQueryId = 0;

private:
  void CallMessageHandler(std::shared_ptr<ServiceMessage> p_ServiceMessage);
  void PerformRequest(std::shared_ptr<RequestMessage> p_RequestMessage);

  using Object = td::td_api::object_ptr<td::td_api::Object>;
  void Init();
  void InitProxy();
  void InitConfig();
  void Cleanup();
  void CleanupConfig();
  void ProcessService();
  void ProcessResponse(td::ClientManager::Response response);
  void ProcessUpdate(td::td_api::object_ptr<td::td_api::Object> update);
  void ProcessStatusUpdate(int64_t p_UserId,
                           td::td_api::object_ptr<td::td_api::UserStatus> p_Status);
  std::function<void(Object)> CreateAuthQueryHandler();
  void OnAuthStateUpdate();
  void SendQuery(td::td_api::object_ptr<td::td_api::Function> f, std::function<void(Object)> handler);
  void CheckAuthError(Object object);
  void CreateChat(Object p_Object);
  std::string GetRandomString(size_t p_Len);
  std::uint64_t GetNextQueryId();
  std::int64_t GetSenderId(td::td_api::object_ptr<td::td_api::MessageSender>&& p_TdMessageSender);
  void ProcessMentionEntities(td::td_api::object_ptr<td::td_api::formattedText>& p_FormattedText);
  struct MentionInfo
  {
    size_t bytePos;          // byte offset of displayName in processed text
    std::string displayName; // whole name shown in text, spaces included
    std::string userId;
  };
  std::string PreprocessMentionText(const std::string& p_Text,
                                    const std::map<std::string, std::string>& p_Mentions,
                                    std::vector<MentionInfo>& p_MentionInfos);
  void AddMentionEntities(td::td_api::object_ptr<td::td_api::formattedText>& p_FormattedText,
                          const std::vector<MentionInfo>& p_MentionInfos);
  std::string GetText(td::td_api::object_ptr<td::td_api::formattedText>&& p_FormattedText,
                      std::string* p_RichText = nullptr);
  void TdMessageContentConvert(td::td_api::MessageContent& p_TdMessageContent, int64_t p_SenderId,
                               std::string& p_Text, std::string& p_FileInfo,
                               std::string* p_RichText = nullptr);
  void TdMessageConvert(td::td_api::message& p_TdMessage, ChatMessage& p_ChatMessage);
  void DownloadFile(std::string p_ChatId, std::string p_MsgId, std::string p_FileId, std::string p_DownloadId,
                    DownloadFileAction p_DownloadFileAction, uint64_t p_RequestId = 0);
  void ReportFileDownload(const std::string& p_ChatId, const std::string& p_MsgId, const std::string& p_FileId,
                          DownloadFileAction p_Action, uint64_t p_RequestId, const std::string& p_Path = {});
  void RequestSponsoredMessagesIfNeeded();
  uint64_t TakePendingSend(int64_t p_ChatId, int64_t p_PendingMsgId);
  void GetSponsoredMessages(const std::string& p_ChatId);
  void ViewSponsoredMessage(const std::string& p_ChatId, const std::string& p_MsgId);
  bool IsSponsoredMessageId(const std::string& p_MsgId);
  bool IsGroup(int64_t p_UserId);
  bool IsSelf(int64_t p_UserId);
  std::string GetContactName(int64_t p_UserId);
  void GetChatHistory(int64_t p_ChatId, int64_t p_FromMsgId, int32_t p_Offset, int32_t p_Limit, bool p_Sequence, const std::string& p_DisplayId = "", uint64_t p_RequestId = 0);
  td::td_api::object_ptr<td::td_api::formattedText> GetFormattedText(const std::string& p_Text);
  td::td_api::object_ptr<td::td_api::inputMessageText> GetMessageText(const std::string& p_Text);
  std::string ConvertMarkdownV2ToV1(const std::string& p_Str);
  void SetProtocolUiControl(bool p_IsTakeControl);
  std::string GetProfilePhoneNumber();
  void GetMsgReactions(td::td_api::object_ptr<td::td_api::messageInteractionInfo>& p_InteractionInfo,
                       Reactions& p_Reactions);
  void GetReactionsEmojis(td::td_api::object_ptr<td::td_api::availableReactions>& p_AvailableReactions,
                          std::set<std::string>& p_Emojis);
  int64_t GetDummyUserId(const std::string& p_Name);
  void UpdateLastReadOutboxMessage(int64_t p_ChatId, int64_t p_LastReadMsgId);
  void UpdateLastReadInboxMessage(int64_t p_ChatId, int64_t p_LastReadMsgId);

private:
  std::thread m_ServiceThread;
  std::string m_SetupPhoneNumber;
  Config m_Config;
  std::unique_ptr<td::ClientManager> m_ClientManager;
  std::int32_t m_ClientId = 0;
  std::map<std::uint64_t, std::function<void(Object)>> m_Handlers;
  std::mutex m_HandlersMutex;
  td::td_api::object_ptr<td::td_api::AuthorizationState> m_AuthorizationState;
  bool m_IsSetup = false;
  bool m_IsReinit = false;
  bool m_Authorized = false;
  bool m_WasAuthorized = false;
  std::int64_t m_SelfUserId = 0;
  std::uint64_t m_AuthQueryId = 0;
  std::uint64_t m_CurrentQueryId = 0;
  std::mutex m_CurrentQueryIdMutex;
  std::map<int64_t, int64_t> m_LastReadInboxMessage;
  std::map<int64_t, int64_t> m_LastReadOutboxMessage;
  std::map<int64_t, std::set<int64_t>> m_UnreadInboxMessages;
  std::map<int64_t, std::set<int64_t>> m_UnreadOutboxMessages;
  std::map<int64_t, ContactInfo> m_ContactInfos;
  std::map<int64_t, std::string> m_Usernames; // first active username, for mention suggestions
  std::map<int64_t, ChatType> m_ChatTypes;
  // users that are bots, from updateUser, which TDLib sends before any chat that names the user
  std::set<int64_t> m_BotUserIds;
  // The account's Telegram folders in Telegram's order, number and name, from updateChatFolders, and the chats
  // TDLib lists in each (Duet's Show Chats From). Read and written on TDLib's response thread only.
  std::vector<std::pair<int32_t, std::string>> m_ChatFolders;
  std::map<int32_t, std::set<int64_t>> m_ChatFolderChats;
  // Folders whose first getChats has not replied: their membership changes update the set but send nothing, and the
  // reply sends the state once.
  std::set<int32_t> m_LoadingChatFolders;
  // Which chats may become rows in Duet (PCL-2239). A chat does when it is in Telegram's main list, or when it gets a
  // message sent while this backend runs. Loading a folder's list makes TDLib load the archive too, and for an archived
  // supergroup or channel whose stored state is behind it replays the missed messages, edits and deletions as updates
  // (getChannelDifference, td MessagesManager.cpp 12908, 35013, 35022, 35119), dated before this run. Without this
  // rule each would make a row. Response thread only.
  int64_t m_RunStart = 0;
  std::set<int64_t> m_MainListChats;
  std::set<int64_t> m_LiveMessageChats;
  bool MayMakeRow(int64_t chat) const
  {
    return !m_IncludeForumTopics || m_MainListChats.count(chat) || m_LiveMessageChats.count(chat);
  }
  void SetMainListMember(int64_t chat, bool isMember)
  {
    if (isMember) m_MainListChats.insert(chat);
    else m_MainListChats.erase(chat);
  }
  std::shared_ptr<ChatFoldersNotify> ChatFoldersState(uint64_t p_RequestId) const;
  void SetChatFolderMember(int64_t p_ChatId, int32_t p_FolderId, bool p_IsMember);
  int64_t m_CurrentChat = 0;
  std::map<uint32_t, int64_t> m_ViewChats; // view -> its current chat
  std::map<int64_t, int> m_OpenChatRefs; // open TDLib chat -> number of views showing it
  // (chat, pending message id) -> requestId of the send, until TDLib reports its outcome
  std::map<std::pair<int64_t, int64_t>, uint64_t> m_PendingSends;
  std::mutex m_PendingSendsMutex;
  const char m_SponsoredMessageMsgIdPrefix = '+';
  std::map<std::string, std::set<std::string>> m_SponsoredMessageIds;
  int m_ProfileDirVersion = 0;
  bool m_WasOnline = false;
  std::mutex m_Mutex;
  static const int s_CacheDirVersion = 2;
};

// Public interface
extern "C" TgChat* CreateTgChat()
{
  return new TgChat();
}

TgChat::TgChat()
  : m_Impl(std::make_unique<Impl>())
{
}

TgChat::~TgChat()
{
}

std::string TgChat::GetProfileId() const
{
  return m_Impl->GetProfileId();
}

std::string TgChat::GetProfileDisplayName() const
{
  return m_Impl->GetProfileDisplayName();
}

bool TgChat::HasFeature(ProtocolFeature p_ProtocolFeature) const
{
  return m_Impl->HasFeature(p_ProtocolFeature);
}

bool TgChat::IsGroupChat(const std::string& p_ChatId) const
{
  int64_t chatId = ChatNumber(p_ChatId);
  return (chatId < 0);
}

std::string TgChat::GetSelfId() const
{
  return m_Impl->GetSelfId();
}

bool TgChat::SetupProfile(const std::string& p_ProfilesDir, std::string& p_ProfileId)
{
  return m_Impl->SetupProfile(p_ProfilesDir, p_ProfileId);
}

bool TgChat::LoadProfile(const std::string& p_ProfilesDir, const std::string& p_ProfileId)
{
  return m_Impl->LoadProfile(p_ProfilesDir, p_ProfileId);
}

bool TgChat::CloseProfile()
{
  return m_Impl->CloseProfile();
}

bool TgChat::Login()
{
  return m_Impl->Login();
}

bool TgChat::Logout()
{
  return m_Impl->Logout();
}

void TgChat::Process()
{
  m_Impl->Process();
}

void TgChat::SendRequest(std::shared_ptr<RequestMessage> p_RequestMessage)
{
  m_Impl->SendRequest(p_RequestMessage);
}

void TgChat::SetMessageHandler(const std::function<void(std::shared_ptr<ServiceMessage>)>& p_MessageHandler)
{
  m_Impl->SetMessageHandler(p_MessageHandler);
}

// Implementation
std::string TgChat::Impl::GetProfileId() const
{
  return m_ProfileId;
}

std::string TgChat::Impl::GetProfileDisplayName() const
{
  std::string profileDisplayName = m_Config.Get("profile_display_name");
  return profileDisplayName;
}

bool TgChat::Impl::HasFeature(ProtocolFeature p_ProtocolFeature) const
{
  static int customFeatures =
    FeatureTypingTimeout |
    FeatureEditMessagesWithinTwoDays |
    FeatureLimitedReactions |
    FeatureMarkReadEveryView |
    FeatureAutoGetContactsOnLogin |
    FeaturePinChat |
    FeatureArchiveChat |
    FeaturePinMessage;
  return (p_ProtocolFeature & customFeatures);
}

std::string TgChat::Impl::GetSelfId() const
{
  return StrUtil::NumToHex(m_SelfUserId);
}

bool TgChat::Impl::SetupProfile(const std::string& p_ProfilesDir, std::string& p_ProfileId)
{
  m_SetupPhoneNumber = StrUtil::GetPhoneNumber();

  m_ProfileId = m_ProfileId + "_" + m_SetupPhoneNumber;
  m_ProfileDir = p_ProfilesDir + "/" + m_ProfileId;

  FileUtil::RmDir(m_ProfileDir);
  FileUtil::MkDir(m_ProfileDir);

  MessageCache::AddProfile(m_ProfileId, true /*p_CheckSequence*/, s_CacheDirVersion, true /*p_IsSetup*/,
                           true /*p_AllowReadOnly*/);

  p_ProfileId = m_ProfileId;
  m_IsSetup = true;
  m_Running = true;

  InitConfig();
  Init();

  ProcessService();
  StopAuthInput();

  Cleanup();
  CleanupConfig();

  bool rv = m_IsSetup;
  if (rv)
  {
    m_IsSetup = false;
  }
  else
  {
    FileUtil::RmDir(m_ProfileDir);
  }

  return rv;
}

bool TgChat::Impl::LoadProfile(const std::string& p_ProfilesDir, const std::string& p_ProfileId)
{
  LOG_INFO("load telegram profile");

  m_ProfileDir = p_ProfilesDir + "/" + p_ProfileId;
  m_ProfileId = p_ProfileId;
  MessageCache::AddProfile(m_ProfileId, true /*p_CheckSequence*/, s_CacheDirVersion, false /*p_IsSetup*/,
                           true /*p_AllowReadOnly*/);

  m_ProfileDirVersion = FileUtil::GetDirVersion(m_ProfileDir);
  if (s_TdlibDate < m_ProfileDirVersion)
  {
    std::string versionWarning =
      "downgrading nchat without clean setup is not supported.\n"
      "consider performing a clean setup if issues are encountered:\n"
      "nchat --setup";
    LOG_WARNING("tdlib downgrade from %d:\n%s", m_ProfileDirVersion, versionWarning.c_str());
    std::cerr << "warning: " << versionWarning << "\n";
  }
  else if (s_TdlibDate > m_ProfileDirVersion)
  {
    LOG_INFO("tdlib upgrade from %d", m_ProfileDirVersion);
  }

  InitConfig();
  OwnLoad();

  return true;
}

bool TgChat::Impl::CloseProfile()
{
  if ((s_TdlibDate != m_ProfileDirVersion) && m_WasOnline)
  {
    LOG_INFO("update profile to %d", s_TdlibDate);
    FileUtil::SetDirVersion(m_ProfileDir, s_TdlibDate);
  }

  CleanupConfig();

  m_ProfileDir = "";
  m_ProfileId = "";

  return true;
}

bool TgChat::Impl::Login()
{
  if (!m_Running)
  {
    m_Running = true;
    m_Thread = std::thread(&TgChat::Impl::Process, this);

    Init();
    m_ServiceThread = std::thread(&TgChat::Impl::ProcessService, this);
  }

  return true;
}

bool TgChat::Impl::Logout()
{
  Status::Clear(m_ProfileId, Status::FlagOnline);
  Status::Clear(m_ProfileId, Status::FlagConnecting);

  if (m_Running)
  {
    std::unique_lock<std::mutex> lock(m_ProcessMutex);
    m_Running = false;
    m_ProcessCondVar.notify_one();
  }

  StopAuthInput();

  if (m_Thread.joinable())
  {
    m_Thread.join();
  }

  if (m_ServiceThread.joinable())
  {
    m_ServiceThread.join();
  }

  Cleanup();

  return true;
}

void TgChat::Impl::Process()
{
  while (m_Running)
  {
    std::shared_ptr<RequestMessage> requestMessage;

    {
      std::unique_lock<std::mutex> lock(m_ProcessMutex);
      while (m_RequestsQueue.empty() && m_Running)
      {
        m_ProcessCondVar.wait(lock);
      }

      if (!m_Running)
      {
        break;
      }

      if (!m_MessageHandler)
      {
        LOG_DEBUG("postpone request handling");
        m_ProcessCondVar.wait(lock);
        continue;
      }

      requestMessage = m_RequestsQueue.front();
      m_RequestsQueue.pop_front();
    }

    PerformRequest(requestMessage);
  }
}

void TgChat::Impl::SendRequest(std::shared_ptr<RequestMessage> p_RequestMessage)
{
  std::unique_lock<std::mutex> lock(m_ProcessMutex);
  m_RequestsQueue.push_back(p_RequestMessage);
  m_ProcessCondVar.notify_one();
}

void TgChat::Impl::SetMessageHandler(const std::function<void(std::shared_ptr<ServiceMessage>)>& p_MessageHandler)
{
  m_MessageHandler = p_MessageHandler;
}

void TgChat::Impl::CallMessageHandler(std::shared_ptr<ServiceMessage> p_ServiceMessage)
{
  bool cache = true;
  switch (p_ServiceMessage->GetMessageType()) {
    case NewMessageStatusNotifyType: TopicUpdate<NewMessageStatusNotify>(p_ServiceMessage); break;
    case NewMessageReactionsNotifyType: TopicUpdate<NewMessageReactionsNotify>(p_ServiceMessage); break;
    case NewMessageIsPinnedNotifyType: TopicUpdate<NewMessageIsPinnedNotify>(p_ServiceMessage); break;
    case NewMessageFileNotifyType:
      TopicUpdate<NewMessageFileNotify>(p_ServiceMessage);
      // A transfer failure has no filename or MIME type. Retain the cached message metadata.
      cache = ProtocolUtil::FileInfoFromHex(std::static_pointer_cast<NewMessageFileNotify>(p_ServiceMessage)->fileInfo)
                .fileStatus != FileStatusDownloadFailed;
      break;
    case DeleteMessageNotifyType: TopicUpdate<DeleteMessageNotify>(p_ServiceMessage); break;
    default: break;
  }
  if (cache) MessageCache::AddFromServiceMessage(m_ProfileId, p_ServiceMessage);

  if (!m_MessageHandler)
  {
    LOG_DEBUG("message handler not set");
    return;
  }

  m_MessageHandler(p_ServiceMessage);
}

void TgChat::Impl::PerformRequest(std::shared_ptr<RequestMessage> p_RequestMessage)
{
  // *INDENT-OFF*
  switch (p_RequestMessage->GetMessageType())
  {
    case GetContactsRequestType:
      {
        LOG_DEBUG("Get contacts");
        Status::Set(m_ProfileId, Status::FlagFetching);

        SendQuery(td::td_api::make_object<td::td_api::getContacts>(),
                  [this, p_RequestMessage](Object object)
        {
          Status::Clear(m_ProfileId, Status::FlagFetching);

          if (object->get_id() == td::td_api::error::ID) return;

          auto users = td::move_tl_object_as<td::td_api::users>(object);
          if (users->user_ids_.size() == 0) return;

          std::vector<std::string> userIds;
          for (auto userId : users->user_ids_)
          {
            std::string userIdStr = StrUtil::NumToHex(userId);
            userIds.push_back(userIdStr);
          }

          std::shared_ptr<DeferGetUserDetailsRequest> deferGetUserDetailsRequest =
            std::make_shared<DeferGetUserDetailsRequest>();
          deferGetUserDetailsRequest->userIds = userIds;
          deferGetUserDetailsRequest->requestId = p_RequestMessage->requestId;
          SendRequest(deferGetUserDetailsRequest);
        });
      }
      break;

    case GetChatsRequestType:
      {
        LOG_DEBUG("Get chats");
        Status::Set(m_ProfileId, Status::FlagFetching);
        std::shared_ptr<GetChatsRequest> getChatsRequest =
          std::static_pointer_cast<GetChatsRequest>(p_RequestMessage);
        m_IncludeForumTopics = m_IncludeForumTopics || getChatsRequest->includeForumTopics;
        int32_t limit = std::numeric_limits<int32_t>::max(); // no limit

        SendQuery(td::td_api::make_object<td::td_api::getChats>(nullptr, limit),
                  [this, getChatsRequest](Object object)
        {
          Status::Clear(m_ProfileId, Status::FlagFetching);

          if (object->get_id() == td::td_api::error::ID) return;

          // A window that asks for its chats also learns the folders, which TDLib announced before it attached.
          CallMessageHandler(ChatFoldersState(getChatsRequest->requestId));

          auto chats = td::move_tl_object_as<td::td_api::chats>(object);
          const bool noFilter = getChatsRequest->chatIds.empty();
          if (chats->chat_ids_.size() == 0 && !noFilter) return;

          std::vector<std::string> chatIds;
          std::vector<ChatInfo> chatInfos;
          for (auto chatId : chats->chat_ids_)
          {
            std::string chatIdStr = StrUtil::NumToHex(chatId);
            if (noFilter || getChatsRequest->chatIds.count(chatIdStr))
            {
              chatIds.push_back(chatIdStr);
            }
          }

          std::shared_ptr<DeferGetChatDetailsRequest> deferGetChatDetailsRequest =
            std::make_shared<DeferGetChatDetailsRequest>();
          deferGetChatDetailsRequest->chatIds = chatIds;
          deferGetChatDetailsRequest->requestId = getChatsRequest->requestId;
          deferGetChatDetailsRequest->wholeList = noFilter;
          SendRequest(deferGetChatDetailsRequest);
        });
      }
      break;

    case GetStatusRequestType:
      {
        LOG_DEBUG("Get status");

        std::shared_ptr<GetStatusRequest> getStatusRequest =
          std::static_pointer_cast<GetStatusRequest>(p_RequestMessage);

        std::int64_t userId = StrUtil::NumFromHex<int64_t>(getStatusRequest->userId);

        if (IsGroup(userId) || IsSelf(userId)) return;

        Status::Set(m_ProfileId, Status::FlagFetching);

        auto get_user = td::td_api::make_object<td::td_api::getUser>();
        get_user->user_id_ = userId;
        SendQuery(std::move(get_user),
                  [this](Object object)
        {
          Status::Clear(m_ProfileId, Status::FlagFetching);

          if (object->get_id() == td::td_api::error::ID) return;

          auto tuser = td::move_tl_object_as<td::td_api::user>(object);

          if (!tuser) return;

          ProcessStatusUpdate(tuser->id_, std::move(tuser->status_));
        });
      }
      break;

    case DeferGetChatDetailsRequestType:
      {
        LOG_DEBUG("Get chat details");

        std::shared_ptr<DeferGetChatDetailsRequest> deferGetChatDetailsRequest =
          std::static_pointer_cast<DeferGetChatDetailsRequest>(p_RequestMessage);

        const uint64_t requestId = deferGetChatDetailsRequest->requestId;
        const bool isGetTypeOnly = deferGetChatDetailsRequest->isGetTypeOnly;
        const std::vector<std::string>& chatIds = deferGetChatDetailsRequest->chatIds;
        // A whole chat list is answered when each chat's details and all of each forum's topic pages have been, or
        // have failed; then the window that asked is told, once, and writes Duet's picker file (PCL-2294). Answers come
        // on TDLib's thread, so the count is atomic, and the loop holds one share, so an empty list is answered too.
        std::function<void()> answered;
        if (deferGetChatDetailsRequest->wholeList)
        {
          auto remaining = std::make_shared<std::atomic<size_t>>(chatIds.size() + 1);
          answered = [this, remaining, requestId]()
          {
            if (--*remaining) return;
            auto done = std::make_shared<ChatListAnsweredNotify>(m_ProfileId);
            done->requestId = requestId;
            CallMessageHandler(done);
          };
        }
        for (auto& chatId : chatIds)
        {
          Status::Set(m_ProfileId, Status::FlagFetching);
          std::int64_t chatIdNum = ChatNumber(chatId);

          auto get_chat = td::td_api::make_object<td::td_api::getChat>();
          get_chat->chat_id_ = chatIdNum;
          SendQuery(std::move(get_chat),
                    [this, chatId, isGetTypeOnly, requestId, answered](Object object)
          {
            Status::Clear(m_ProfileId, Status::FlagFetching);

            if (object->get_id() == td::td_api::error::ID)
            {
              LOG_WARNING("get chat details failed %s", chatId.c_str());
              if (answered) answered();
              return;
            }

            auto tchat = td::move_tl_object_as<td::td_api::chat>(object);

            if (!tchat)
            {
              if (answered) answered();
              return;
            }

            bool isPerson = false;
            if (tchat->type_->get_id() == td::td_api::chatTypePrivate::ID)
            {
              m_ChatTypes[tchat->id_] = ChatPrivate;
              const int64_t userId = static_cast<const td::td_api::chatTypePrivate&>(*tchat->type_).user_id_;
              isPerson = !m_BotUserIds.count(userId) && !IsSelf(userId);
            }
            else if (tchat->type_->get_id() == td::td_api::chatTypeSupergroup::ID)
            {
              auto typeSupergroup =
                td::move_tl_object_as<td::td_api::chatTypeSupergroup>(tchat->type_);
              m_SupergroupChats[typeSupergroup->supergroup_id_] = tchat->id_;
              if (typeSupergroup->is_channel_)
              {
                m_ChatTypes[tchat->id_] = ChatSuperGroupChannel;
              }
              else
              {
                m_ChatTypes[tchat->id_] = ChatSuperGroup;
              }
            }
            else if (tchat->type_->get_id() == td::td_api::chatTypeBasicGroup::ID)
            {
              m_ChatTypes[tchat->id_] = ChatBasicGroup;
            }
            else if (tchat->type_->get_id() == td::td_api::chatTypeSecret::ID)
            {
              m_ChatTypes[tchat->id_] = ChatSecret;
              const int64_t userId = static_cast<const td::td_api::chatTypeSecret&>(*tchat->type_).user_id_;
              isPerson = !m_BotUserIds.count(userId) && !IsSelf(userId);
            }
            else
            {
              LOG_WARNING("unknown chat type %d", tchat->type_->get_id());
            }

            if (isGetTypeOnly) return;

            bool forum = tchat->view_as_topics_;
            for (const auto& group : m_SupergroupChats)
              if (group.second == tchat->id_ && m_ForumSupergroups.count(group.first)) forum = true;

            // PCL-2294: Telegram's counts for the chat, and its mute computed once, from its own setting or, when it uses
            // the default, its kind's, which updateNewChat recorded before any answer names the chat.
            m_Counts[{tchat->id_, 0}].forum = forum;
            const bool counted = CountRead(tchat->id_, 0, tchat->unread_count_, tchat->unread_mention_count_,
                                           tchat->notification_settings_.get());

            ChatInfo chatInfo;
            chatInfo.id = StrUtil::NumToHex(tchat->id_);
            chatInfo.isUnread = (tchat->unread_count_ > 0);
            chatInfo.isUnreadMention = (tchat->unread_mention_count_ > 0);
            chatInfo.isMuted = CountMuted(tchat->id_, 0);
            int64_t lastMessageTimeSec =
              (tchat->last_message_ != nullptr) ? tchat->last_message_->date_ : 0;
            int64_t lastMessageHash =
              (tchat->last_message_ != nullptr) ? (std::hash<std::string>{ } (StrUtil::NumToHex(tchat->last_message_->id_)) % 256) : 0;

            bool isPinned = false;
            bool isArchived = false;
            int64_t lastMessageTime = (lastMessageTimeSec * 1000) + lastMessageHash;
            for (auto& position : tchat->positions_)
            {
              auto chatList = td::move_tl_object_as<td::td_api::ChatList>(position->list_);
              if (chatList && (chatList->get_id() == td::td_api::chatListMain::ID))
              {
                isPinned = position->is_pinned_;
                if (isPinned)
                {
                  lastMessageTime = position->order_;
                }
              }
              else if (chatList && (chatList->get_id() == td::td_api::chatListArchive::ID))
              {
                isArchived = true;
              }
            }

            chatInfo.isPinned = isPinned;
            chatInfo.isArchived = isArchived;
            chatInfo.lastMessageTime = lastMessageTime;
            chatInfo.actualLastMessageTime = lastMessageTimeSec * 1000;
            if (m_IncludeForumTopics && tchat->last_message_) {
              ChatMessage last; TdMessageConvert(*tchat->last_message_, last); chatInfo.lastMessageText = (last.isOutgoing ? "You: " : "") + (last.text.empty() && !last.fileInfo.empty() ? "Attachment" : RichText::Preview(last.richText, last.text)); RichText::Message decoded; chatInfo.lastMessageNative = !(last.text.empty() && !last.fileInfo.empty()) && RichText::Decode(last.richText, decoded);
            }

            std::vector<ChatInfo> chatInfos;
            chatInfos.push_back(chatInfo);

            // The chat's name, first, to the window that asked: TDLib names a chat once, in updateNewChat, and a window
            // that attached after that, such as a float, has no other way to learn it (PCL-2294). It is what every
            // window attached then holds: the chat's title, or the user's details where updateUser changed them since.
            {
              const auto known = m_ContactInfos.find(tchat->id_);
              ContactInfo contactInfo;
              if (known != m_ContactInfos.end()) contactInfo = known->second;
              contactInfo.id = chatInfo.id;
              if (known == m_ContactInfos.end()) contactInfo.name = tchat->title_;
              auto names = std::make_shared<NewContactsNotify>(m_ProfileId);
              names->requestId = requestId;
              names->contactInfos.push_back(contactInfo);
              CallMessageHandler(names);
            }

            std::shared_ptr<NewChatsNotify> newChatsNotify =
              std::make_shared<NewChatsNotify>(m_ProfileId);
            newChatsNotify->success = true;
            newChatsNotify->requestId = requestId;
            newChatsNotify->chatInfos = chatInfos;
            CallMessageHandler(newChatsNotify);
            // To every window when a count or the mute changed, otherwise to the window that asked.
            CountSend(tchat->id_, 0, counted ? 0 : requestId);
            if (isPerson)
            {
              auto personChatNotify = std::make_shared<PersonChatNotify>(m_ProfileId);
              personChatNotify->chatId = chatInfo.id;
              CallMessageHandler(personChatNotify);
            }

            const bool topics = m_IncludeForumTopics && forum;
            if (topics) FetchForumTopics(tchat->id_, tchat->title_, 0, 0, 0, requestId, answered);
            UpdateLastReadOutboxMessage(tchat->id_, tchat->last_read_outbox_message_id_);
            UpdateLastReadInboxMessage(tchat->id_, tchat->last_read_inbox_message_id_);
            if (!topics && answered) answered();
          });
        }
        if (answered) answered();
      }
      break;

    case DeferGetUserDetailsRequestType:
      {
        LOG_DEBUG("Get user details");

        std::shared_ptr<DeferGetUserDetailsRequest> deferGetUserDetailsRequest =
          std::static_pointer_cast<DeferGetUserDetailsRequest>(p_RequestMessage);
        const std::vector<std::string>& userIds = deferGetUserDetailsRequest->userIds;

        // Each batch owns its completion count; concurrent windows cannot complete
        // one another's request or borrow its requester identity.
        auto remaining = std::make_shared<size_t>(userIds.size());
        const uint64_t requestId = deferGetUserDetailsRequest->requestId;

        Status::Set(m_ProfileId, Status::FlagFetching);

        for (auto& userId : userIds)
        {
          std::int64_t userIdNum = StrUtil::NumFromHex<int64_t>(userId);
          auto get_user = td::td_api::make_object<td::td_api::getUser>();
          get_user->user_id_ = userIdNum;
          SendQuery(std::move(get_user),
                    [this, remaining, requestId](Object object)
          {
            if (object->get_id() != td::td_api::error::ID)
            {
              auto tuser = td::move_tl_object_as<td::td_api::user>(object);
              if (tuser)
              {
                const int64_t contactId = tuser->id_;
                ContactInfo contactInfo;
                contactInfo.id = StrUtil::NumToHex(contactId);
                contactInfo.name =
                  tuser->first_name_ + (tuser->last_name_.empty() ? "" : " " + tuser->last_name_);
                contactInfo.phone = tuser->phone_number_;
                contactInfo.isSelf = IsSelf(contactId);

                std::unique_lock<std::mutex> lock(m_Mutex);
                m_ContactInfos[contactId] = contactInfo;
                lock.unlock();
              }
            }

            std::unique_lock<std::mutex> lock(m_Mutex);
            std::vector<ContactInfo> contactInfos;
            if (--*remaining == 0)
            {
              for (const auto& contactInfo : m_ContactInfos)
              {
                contactInfos.push_back(contactInfo.second);
              }

              Status::Clear(m_ProfileId, Status::FlagFetching);
            }

            lock.unlock();

            if (!contactInfos.empty())
            {
              std::shared_ptr<NewContactsNotify> newContactsNotify =
                std::make_shared<NewContactsNotify>(m_ProfileId);
              newContactsNotify->fullSync = true;
              newContactsNotify->requestId = requestId;
              newContactsNotify->contactInfos = contactInfos;
              CallMessageHandler(newContactsNotify);
            }
          });
        }
      }
      break;

    case GetMessageRequestType:
      {
        LOG_DEBUG("Get message");
        std::shared_ptr<GetMessageRequest> getMessageRequest =
          std::static_pointer_cast<GetMessageRequest>(p_RequestMessage);

        if (getMessageRequest->replyPreview)
        {
          // An exact preview result never enters history or the pending visit path.
          auto result = std::make_shared<NewMessagesNotify>(m_ProfileId);
          result->chatId = getMessageRequest->chatId;
          result->previewMsgId = getMessageRequest->msgId;
          result->requestId = getMessageRequest->requestId;
          if (getMessageRequest->cached && MessageCache::GetOneMessage(m_ProfileId,
                result->chatId, result->previewMsgId, result->chatMessages))
          {
            result->success = !result->chatMessages.front().isDeleted;
            result->cached = true;
            CallMessageHandler(result);
            return;
          }
          SendQuery(td::td_api::make_object<td::td_api::getMessage>(ChatNumber(result->chatId),
                      StrUtil::NumFromHex<int64_t>(result->previewMsgId)),
            [this, result](Object object)
            {
              if (object->get_id() == td::td_api::message::ID)
              {
                auto message = td::move_tl_object_as<td::td_api::message>(object);
                ChatMessage converted;
                TdMessageConvert(*message, converted);
                if (converted.id == result->previewMsgId)
                {
                  result->success = true;
                  result->chatMessages = { converted };
                  // Keep the actual topic identity for navigation and cache lookup.
                  result->chatId = MessageChatId(*message);
                }
              }
              CallMessageHandler(result);
            });
          break;
        }

        if (getMessageRequest->cached)
        {
          if (MessageCache::FetchOneMessage(m_ProfileId, getMessageRequest->chatId,
                                            getMessageRequest->msgId, false /*p_Sync*/,
                                            getMessageRequest->requestId))
          {
            return;
          }
        }

        int64_t chatId = ChatNumber(getMessageRequest->chatId);
        int64_t fromMsgId = StrUtil::NumFromHex<int64_t>(getMessageRequest->msgId);
        int32_t offset = -1; // to get fromMsgId itself
        int32_t limit = 1;
        bool sequence = false; // out-of-sequence single message
        GetChatHistory(chatId, fromMsgId, offset, limit, sequence, getMessageRequest->chatId,
                       getMessageRequest->requestId);
      }
      break;

    case GetMessagesRequestType:
      {
        LOG_DEBUG("Get messages");
        std::shared_ptr<GetMessagesRequest> getMessagesRequest =
          std::static_pointer_cast<GetMessagesRequest>(p_RequestMessage);

        if (!getMessagesRequest->fromMsgId.empty() ||
            (getMessagesRequest->limit == std::numeric_limits<int>::max()))
        {
          if (MessageCache::FetchMessagesFrom(m_ProfileId, getMessagesRequest->chatId,
                                              getMessagesRequest->fromMsgId,
                                              getMessagesRequest->limit, false /* p_Sync */,
                                              getMessagesRequest->requestId))
          {
            return;
          }
        }

        int64_t chatId = ChatNumber(getMessagesRequest->chatId);
        int64_t fromMsgId = StrUtil::NumFromHex<int64_t>(getMessagesRequest->fromMsgId);
        int32_t offset = 0;
        int32_t limit = getMessagesRequest->limit;
        bool sequence = true; // in-sequence history request
        GetChatHistory(chatId, fromMsgId, offset, limit, sequence, getMessagesRequest->chatId,
                       getMessagesRequest->requestId);
      }
      break;

    case SendMessageRequestType:
      {
        LOG_DEBUG("Send message");
        Status::Set(m_ProfileId, Status::FlagSending);
        std::shared_ptr<SendMessageRequest> sendMessageRequest =
          std::static_pointer_cast<SendMessageRequest>(
          p_RequestMessage);

        auto send_message = td::td_api::make_object<td::td_api::sendMessage>();
        send_message->chat_id_ = ChatNumber(sendMessageRequest->chatId);
        send_message->topic_id_ = TelegramForum::SendTopic(sendMessageRequest->chatId);

        if (!sendMessageRequest->chatMessage.quotedId.empty())
        {
          send_message->reply_to_ =
            td::td_api::make_object<td::td_api::inputMessageReplyToMessage>(StrUtil::NumFromHex<int64_t>(sendMessageRequest->chatMessage.quotedId),
                                                                            nullptr /*quote_*/, 0 /*checklist_task_id_*/, "" /*poll_option_id_*/);
        }

        const auto& mentions = sendMessageRequest->chatMessage.mentions;

        // Preprocess mentions in raw text before markdown parsing
        std::vector<MentionInfo> mentionInfos;
        std::string processedText = sendMessageRequest->chatMessage.text;
        if (!mentions.empty())
        {
          processedText = PreprocessMentionText(processedText, mentions, mentionInfos);
        }

        if (sendMessageRequest->chatMessage.fileInfo.empty())
        {
          auto message_content = GetMessageText(processedText);
          if (!mentionInfos.empty())
          {
            AddMentionEntities(message_content->text_, mentionInfos);
          }
          send_message->input_message_content_ = std::move(message_content);
        }
        else
        {
          td::td_api::object_ptr<td::td_api::formattedText> formatted_text;
          if (!processedText.empty())
          {
            formatted_text = GetFormattedText(processedText);
            if (!mentionInfos.empty())
            {
              AddMentionEntities(formatted_text, mentionInfos);
            }
          }

          static const int attachmentSendType = AppConfig::GetNum("attachment_send_type");
          FileInfo fileInfo =
            ProtocolUtil::FileInfoFromHex(sendMessageRequest->chatMessage.fileInfo);
          std::vector<std::string> mimeParts = StrUtil::Split(fileInfo.fileType, '/');
          std::string mimeType = mimeParts.at(0);
          std::string mimeSubType = (mimeParts.size() > 1) ? mimeParts.at(1) : "";

          bool hasText = !processedText.empty();
          bool hasQuote = !sendMessageRequest->chatMessage.quotedId.empty();
          bool isSendAsSpecial = (attachmentSendType >= AttachmentSendAsSticker) && !hasText && !hasQuote;

          if (isSendAsSpecial && (mimeSubType == "webp"))
          {
            auto message_content = td::td_api::make_object<td::td_api::inputMessageSticker>();
            message_content->sticker_ = td::td_api::make_object<td::td_api::inputSticker>();
            message_content->sticker_->sticker_ =
              td::td_api::make_object<td::td_api::inputFileLocal>(fileInfo.filePath);
            send_message->input_message_content_ = std::move(message_content);
          }
          else if (isSendAsSpecial && (mimeSubType == "mp4" || mimeSubType == "x-m4v" || mimeSubType == "gif"))
          {
            auto message_content = td::td_api::make_object<td::td_api::inputMessageAnimation>();
            message_content->animation_ = td::td_api::make_object<td::td_api::inputAnimation>();
            message_content->animation_->animation_ =
              td::td_api::make_object<td::td_api::inputFileLocal>(fileInfo.filePath);
            send_message->input_message_content_ = std::move(message_content);
          }
          else if (attachmentSendType && (mimeType == "audio"))
          {
            auto message_content = td::td_api::make_object<td::td_api::inputMessageAudio>();
            message_content->audio_ = td::td_api::make_object<td::td_api::inputAudio>();
            message_content->audio_->audio_ =
              td::td_api::make_object<td::td_api::inputFileLocal>(fileInfo.filePath);
            message_content->caption_ = std::move(formatted_text);
            send_message->input_message_content_ = std::move(message_content);
          }
          else if (attachmentSendType && (mimeType == "video"))
          {
            auto message_content = td::td_api::make_object<td::td_api::inputMessageVideo>();
            message_content->video_ = td::td_api::make_object<td::td_api::inputVideo>();
            message_content->video_->video_ =
              td::td_api::make_object<td::td_api::inputFileLocal>(fileInfo.filePath);
            message_content->caption_ = std::move(formatted_text);
            send_message->input_message_content_ = std::move(message_content);
          }
          else if (attachmentSendType && (mimeType == "image"))
          {
            auto message_content = td::td_api::make_object<td::td_api::inputMessagePhoto>();
            message_content->photo_ = td::td_api::make_object<td::td_api::inputPhoto>();
            message_content->photo_->photo_ =
              td::td_api::make_object<td::td_api::inputFileLocal>(fileInfo.filePath);
            message_content->caption_ = std::move(formatted_text);
            send_message->input_message_content_ = std::move(message_content);
          }
          else
          {
            auto message_content = td::td_api::make_object<td::td_api::inputMessageDocument>();
            message_content->document_ = td::td_api::make_object<td::td_api::inputDocument>();
            message_content->document_->document_ =
              td::td_api::make_object<td::td_api::inputFileLocal>(fileInfo.filePath);
            message_content->caption_ = std::move(formatted_text);
            send_message->input_message_content_ = std::move(message_content);
          }
        }

        SendQuery(std::move(send_message),
                  [this, sendMessageRequest](Object object)
        {
          Status::Clear(m_ProfileId, Status::FlagSending);

          if (object->get_id() == td::td_api::error::ID)
          {
            auto failed = std::make_shared<SendMessageNotify>(m_ProfileId);
            failed->success = false;
            failed->chatId = sendMessageRequest->chatId;
            failed->chatMessage = sendMessageRequest->chatMessage;
            failed->requestId = sendMessageRequest->requestId;
            CallMessageHandler(failed);
            return;
          }

          const bool pending = object->get_id() == td::td_api::message::ID &&
            static_cast<td::td_api::message&>(*object).sending_state_ != nullptr;
          if ((sendMessageRequest->requestId != 0) && pending)
          {
            auto& sent = static_cast<td::td_api::message&>(*object);
            std::lock_guard<std::mutex> lock(m_PendingSendsMutex);
            m_PendingSends[std::make_pair(sent.chat_id_, sent.id_)] = sendMessageRequest->requestId;
          }

          std::shared_ptr<SendMessageNotify> sendMessageNotify =
            std::make_shared<SendMessageNotify>(m_ProfileId);
          sendMessageNotify->success = true;
          sendMessageNotify->pending = pending;
          sendMessageNotify->requestId = sendMessageRequest->requestId;

          sendMessageNotify->chatId = sendMessageRequest->chatId;
          sendMessageNotify->chatMessage = sendMessageRequest->chatMessage;
          CallMessageHandler(sendMessageNotify);
        });
      }
      break;

    case EditMessageRequestType:
      {
        LOG_DEBUG("Edit message");
        Status::Set(m_ProfileId, Status::FlagSending);
        std::shared_ptr<EditMessageRequest> editMessageRequest =
          std::static_pointer_cast<EditMessageRequest>(p_RequestMessage);

        const auto& editMentions = editMessageRequest->chatMessage.mentions;

        // Preprocess mentions in raw text before markdown parsing
        std::vector<MentionInfo> editMentionInfos;
        std::string editProcessedText = editMessageRequest->chatMessage.text;
        if (!editMentions.empty())
        {
          editProcessedText = PreprocessMentionText(editProcessedText, editMentions, editMentionInfos);
        }

        if (editMessageRequest->chatMessage.fileInfo.empty())
        {
          auto edit_message = td::td_api::make_object<td::td_api::editMessageText>();
          edit_message->chat_id_ = ChatNumber(editMessageRequest->chatId);
          edit_message->message_id_ = StrUtil::NumFromHex<int64_t>(editMessageRequest->msgId);

          auto message_content = GetMessageText(editProcessedText);
          if (!editMentionInfos.empty())
          {
            AddMentionEntities(message_content->text_, editMentionInfos);
          }
          edit_message->input_message_content_ = std::move(message_content);

          SendQuery(std::move(edit_message),
                    [this, editMessageRequest](Object object)
          {
            Status::Clear(m_ProfileId, Status::FlagSending);

            if (object->get_id() == td::td_api::error::ID)
            {
              auto failed = std::make_shared<SendMessageNotify>(m_ProfileId);
              failed->success = false;
              failed->chatId = editMessageRequest->chatId;
              failed->chatMessage = editMessageRequest->chatMessage;
              failed->chatMessage.id = editMessageRequest->msgId;
              failed->requestId = editMessageRequest->requestId;
              CallMessageHandler(failed);
              auto error = td::move_tl_object_as<td::td_api::error>(object);
              LOG_WARNING("Edit message text error: %s", error->message_.c_str());
            }
          });
        }
        else
        {
          auto edit_message = td::td_api::make_object<td::td_api::editMessageCaption>();
          edit_message->chat_id_ = ChatNumber(editMessageRequest->chatId);
          edit_message->message_id_ = StrUtil::NumFromHex<int64_t>(editMessageRequest->msgId);

          auto message_content = GetFormattedText(editProcessedText);
          if (!editMentionInfos.empty())
          {
            AddMentionEntities(message_content, editMentionInfos);
          }
          edit_message->caption_ = std::move(message_content);

          SendQuery(std::move(edit_message),
                    [this, editMessageRequest](Object object)
          {
            Status::Clear(m_ProfileId, Status::FlagSending);

            if (object->get_id() == td::td_api::error::ID)
            {
              auto failed = std::make_shared<SendMessageNotify>(m_ProfileId);
              failed->success = false;
              failed->chatId = editMessageRequest->chatId;
              failed->chatMessage = editMessageRequest->chatMessage;
              failed->chatMessage.id = editMessageRequest->msgId;
              failed->requestId = editMessageRequest->requestId;
              CallMessageHandler(failed);
              auto error = td::move_tl_object_as<td::td_api::error>(object);
              LOG_WARNING("Edit message caption error: %s", error->message_.c_str());
            }
          });
        }
      }
      break;

    case DeferNotifyRequestType:
      {
        std::shared_ptr<DeferNotifyRequest> deferNotifyRequest =
          std::static_pointer_cast<DeferNotifyRequest>(p_RequestMessage);
        CallMessageHandler(deferNotifyRequest->serviceMessage);
      }
      break;

    case MarkMessageReadRequestType:
      {
        LOG_DEBUG("Mark message read");
        std::shared_ptr<MarkMessageReadRequest> markMessageReadRequest =
          std::static_pointer_cast<MarkMessageReadRequest>(p_RequestMessage);
        int64_t chatId = ChatNumber(markMessageReadRequest->chatId);

        if (IsSponsoredMessageId(markMessageReadRequest->msgId))
        {
          ViewSponsoredMessage(markMessageReadRequest->chatId, markMessageReadRequest->msgId);
          return;
        }

        if (!markMessageReadRequest->msgId.empty())
        {
          std::vector<std::int64_t> msgIds =
            { StrUtil::NumFromHex<int64_t>(markMessageReadRequest->msgId) };
          auto view_messages = td::td_api::make_object<td::td_api::viewMessages>();
          view_messages->chat_id_ = chatId;
          view_messages->message_ids_ = msgIds;
          view_messages->force_read_ = true;

          SendQuery(std::move(view_messages),
                    [this, markMessageReadRequest](Object object)
          {
            if (object->get_id() == td::td_api::error::ID) return;

            std::shared_ptr<MarkMessageReadNotify> markMessageReadNotify =
              std::make_shared<MarkMessageReadNotify>(m_ProfileId);
            markMessageReadNotify->success = true;
            markMessageReadNotify->chatId = markMessageReadRequest->chatId;
            markMessageReadNotify->msgId = markMessageReadRequest->msgId;
            CallMessageHandler(markMessageReadNotify);
          });
        }

        if (markMessageReadRequest->readAllReactions)
        {
          auto read_all_chat_reactions = td::td_api::make_object<td::td_api::readAllChatReactions>();
          read_all_chat_reactions->chat_id_ = chatId;

          SendQuery(std::move(read_all_chat_reactions),
                    [](Object object)
          {
            if (object->get_id() == td::td_api::error::ID) return;

            LOG_TRACE("Marked reactions read");
          });
        }
      }
      break;

    case DeleteMessageRequestType:
      {
        LOG_DEBUG("Delete message");
        Status::Set(m_ProfileId, Status::FlagUpdating);
        std::shared_ptr<DeleteMessageRequest> deleteMessageRequest =
          std::static_pointer_cast<DeleteMessageRequest>(
          p_RequestMessage);
        int64_t chatId = ChatNumber(deleteMessageRequest->chatId);
        std::vector<std::int64_t> msgIds =
          { StrUtil::NumFromHex<int64_t>(deleteMessageRequest->msgId) };

        auto delete_messages = td::td_api::make_object<td::td_api::deleteMessages>();
        delete_messages->chat_id_ = chatId;
        delete_messages->message_ids_ = msgIds;
        delete_messages->revoke_ = true; // delete for all (if possible)

        SendQuery(std::move(delete_messages),
                  [this, deleteMessageRequest](Object object)
        {
          Status::Clear(m_ProfileId, Status::FlagUpdating);

          std::shared_ptr<DeleteMessageNotify> deleteMessageNotify =
            std::make_shared<DeleteMessageNotify>(m_ProfileId);
          deleteMessageNotify->success = (object->get_id() != td::td_api::error::ID);
          deleteMessageNotify->chatId = deleteMessageRequest->chatId;
          deleteMessageNotify->msgId = deleteMessageRequest->msgId;
          deleteMessageNotify->isOutgoing = true;
          deleteMessageNotify->requestId = deleteMessageRequest->requestId;
          CallMessageHandler(deleteMessageNotify);
        });
      }
      break;

    case DeleteChatRequestType:
      {
        LOG_DEBUG("Delete chat");
        Status::Set(m_ProfileId, Status::FlagUpdating);
        std::shared_ptr<DeleteChatRequest> deleteChatRequest =
          std::static_pointer_cast<DeleteChatRequest>(
          p_RequestMessage);
        int64_t chatId = ChatNumber(deleteChatRequest->chatId);

        auto delete_chat = td::td_api::make_object<td::td_api::deleteChat>();
        delete_chat->chat_id_ = chatId;

        SendQuery(std::move(delete_chat),
                  [this, deleteChatRequest](Object object)
        {
          Status::Clear(m_ProfileId, Status::FlagUpdating);

          if (object->get_id() == td::td_api::error::ID)
          {
            LOG_TRACE("Ignore chat delete error");
          }

          std::shared_ptr<DeleteChatNotify> deleteChatNotify =
            std::make_shared<DeleteChatNotify>(m_ProfileId);
          deleteChatNotify->success = true; // to allow deleting "ghost" chats only existing locally
          deleteChatNotify->chatId = deleteChatRequest->chatId;
          CallMessageHandler(deleteChatNotify);
        });
      }
      break;

    case ArchiveChatRequestType:
      {
        LOG_DEBUG("Archive chat");
        Status::Set(m_ProfileId, Status::FlagUpdating);
        std::shared_ptr<ArchiveChatRequest> archiveChatRequest =
          std::static_pointer_cast<ArchiveChatRequest>(
          p_RequestMessage);
        int64_t chatId = ChatNumber(archiveChatRequest->chatId);
        bool isArchived = archiveChatRequest->isArchived;

        auto add_chat_to_list = td::td_api::make_object<td::td_api::addChatToList>();
        add_chat_to_list->chat_id_ = chatId;
        if (isArchived)
        {
          add_chat_to_list->chat_list_ = td::td_api::make_object<td::td_api::chatListArchive>();
        }
        else
        {
          add_chat_to_list->chat_list_ = td::td_api::make_object<td::td_api::chatListMain>();
        }

        SendQuery(std::move(add_chat_to_list),
                  [this, archiveChatRequest](Object object)
        {
          Status::Clear(m_ProfileId, Status::FlagUpdating);

          if (object->get_id() == td::td_api::error::ID)
          {
            LOG_WARNING("Archive chat error");
          }
        });
      }
      break;

    case PinChatRequestType:
      {
        LOG_DEBUG("Pin chat");
        Status::Set(m_ProfileId, Status::FlagUpdating);
        std::shared_ptr<PinChatRequest> pinChatRequest =
          std::static_pointer_cast<PinChatRequest>(
          p_RequestMessage);
        int64_t chatId = ChatNumber(pinChatRequest->chatId);
        bool isPinned = pinChatRequest->isPinned;

        auto toggle_pin = td::td_api::make_object<td::td_api::toggleChatIsPinned>();
        toggle_pin->chat_id_ = chatId;
        toggle_pin->is_pinned_ = isPinned;
        toggle_pin->chat_list_ = td::td_api::make_object<td::td_api::chatListMain>();

        SendQuery(std::move(toggle_pin),
                  [this, pinChatRequest](Object object)
        {
          Status::Clear(m_ProfileId, Status::FlagUpdating);

          if (object->get_id() == td::td_api::error::ID)
          {
            LOG_WARNING("Pin chat error");
          }
        });
      }
      break;

    case PinMessageRequestType:
      {
        LOG_DEBUG("Pin message");
        Status::Set(m_ProfileId, Status::FlagUpdating);
        std::shared_ptr<PinMessageRequest> pinMessageRequest =
          std::static_pointer_cast<PinMessageRequest>(p_RequestMessage);
        int64_t chatId = ChatNumber(pinMessageRequest->chatId);
        int64_t msgId = StrUtil::NumFromHex<int64_t>(pinMessageRequest->msgId);

        if (pinMessageRequest->isPinned)
        {
          auto pin_message = td::td_api::make_object<td::td_api::pinChatMessage>();
          pin_message->chat_id_ = chatId;
          pin_message->message_id_ = msgId;
          pin_message->disable_notification_ = false;
          pin_message->only_for_self_ = false;

          SendQuery(std::move(pin_message),
                    [this](Object object)
          {
            Status::Clear(m_ProfileId, Status::FlagUpdating);

            if (object->get_id() == td::td_api::error::ID)
            {
              LOG_WARNING("Pin message error");
            }
          });
        }
        else
        {
          auto unpin_message = td::td_api::make_object<td::td_api::unpinChatMessage>();
          unpin_message->chat_id_ = chatId;
          unpin_message->message_id_ = msgId;

          SendQuery(std::move(unpin_message),
                    [this](Object object)
          {
            Status::Clear(m_ProfileId, Status::FlagUpdating);

            if (object->get_id() == td::td_api::error::ID)
            {
              LOG_WARNING("Unpin message error");
            }
          });
        }
      }
      break;

    case SendTypingRequestType:
      {
        LOG_DEBUG("Send typing");
        std::shared_ptr<SendTypingRequest> sendTypingRequest =
          std::static_pointer_cast<SendTypingRequest>(
          p_RequestMessage);
        int64_t chatId = ChatNumber(sendTypingRequest->chatId);
        bool isTyping = sendTypingRequest->isTyping;

        auto send_chat_action = td::td_api::make_object<td::td_api::sendChatAction>();
        send_chat_action->chat_id_ = chatId;
        if (isTyping)
        {
          send_chat_action->action_ = td::td_api::make_object<td::td_api::chatActionTyping>();
        }
        else
        {
          send_chat_action->action_ = td::td_api::make_object<td::td_api::chatActionCancel>();
        }

        SendQuery(std::move(send_chat_action),
                  [this, sendTypingRequest](Object object)
        {
          if (object->get_id() == td::td_api::error::ID) return;

          std::shared_ptr<SendTypingNotify> sendTypingNotify =
            std::make_shared<SendTypingNotify>(m_ProfileId);
          sendTypingNotify->success = true;
          sendTypingNotify->chatId = sendTypingRequest->chatId;
          sendTypingNotify->isTyping = sendTypingRequest->isTyping;
          CallMessageHandler(sendTypingNotify);
        });
      }
      break;

    case SetStatusRequestType:
      {
        LOG_TRACE("Set status");
        std::shared_ptr<SetStatusRequest> setStatusRequest =
          std::static_pointer_cast<SetStatusRequest>(p_RequestMessage);
        bool isOnline = setStatusRequest->isOnline;

        auto option_value = td::td_api::make_object<td::td_api::optionValueBoolean>(isOnline);
        auto set_option =
          td::td_api::make_object<td::td_api::setOption>("online", std::move(option_value));
        SendQuery(std::move(set_option),
                  [this, setStatusRequest, isOnline](Object object)
        {
          if (object->get_id() == td::td_api::error::ID) return;

          std::shared_ptr<SetStatusNotify> setStatusNotify =
            std::make_shared<SetStatusNotify>(m_ProfileId);
          setStatusNotify->success = true;
          setStatusNotify->isOnline = setStatusRequest->isOnline;
          CallMessageHandler(setStatusNotify);

          if (isOnline)
          {
            Status::Clear(m_ProfileId, Status::FlagAway);
          }
          else
          {
            Status::Set(m_ProfileId, Status::FlagAway);
          }
        });
      }
      break;

    case CreateChatRequestType:
      {
        Status::Set(m_ProfileId, Status::FlagUpdating);

        std::shared_ptr<CreateChatRequest> createChatRequest =
          std::static_pointer_cast<CreateChatRequest>(p_RequestMessage);

        ChatType chatType = ChatPrivate;
        int64_t rawUserId = StrUtil::NumFromHex<int64_t>(createChatRequest->userId);
        auto typeIt = m_ChatTypes.find(rawUserId);
        if (typeIt != m_ChatTypes.end())
        {
          chatType = typeIt->second;
        }

        if (chatType == ChatPrivate)
        {
          int64_t userId = StrUtil::NumFromHex<int64_t>(createChatRequest->userId);
          LOG_DEBUG("create chat private %s %lld", createChatRequest->userId.c_str(), userId);
          auto createChat = td::td_api::make_object<td::td_api::createPrivateChat>();
          createChat->user_id_ = userId;
          SendQuery(std::move(createChat), [this](Object obj) { CreateChat(std::move(obj)); });
        }
        else if (chatType == ChatBasicGroup)
        {
          std::string userIdStr = createChatRequest->userId.substr(8); // remove "-100" prefix
          int64_t userId = StrUtil::NumFromHex<int64_t>(userIdStr);
          LOG_DEBUG("create chat basic group %s %lld", createChatRequest->userId.c_str(), userId);
          auto createChat = td::td_api::make_object<td::td_api::createBasicGroupChat>();
          createChat->basic_group_id_ = userId;
          SendQuery(std::move(createChat), [this](Object obj) { CreateChat(std::move(obj)); });
        }
        else if ((chatType == ChatSuperGroup) || (chatType == ChatSuperGroupChannel))
        {
          std::string userIdStr = createChatRequest->userId.substr(8); // remove "-100" prefix
          int64_t userId = StrUtil::NumFromHex<int64_t>(userIdStr);
          LOG_DEBUG("create chat super group %s %lld", createChatRequest->userId.c_str(), userId);
          auto createChat = td::td_api::make_object<td::td_api::createSupergroupChat>();
          createChat->supergroup_id_ = userId;
          SendQuery(std::move(createChat), [this](Object obj) { CreateChat(std::move(obj)); });
        }
      }
      break;

    case DownloadFileRequestType:
      {
        std::shared_ptr<DownloadFileRequest> downloadFileRequest =
          std::static_pointer_cast<DownloadFileRequest>(p_RequestMessage);
        std::string chatId = downloadFileRequest->chatId;
        std::string msgId = downloadFileRequest->msgId;
        std::string fileId = downloadFileRequest->fileId;
        DownloadFileAction downloadFileAction = downloadFileRequest->downloadFileAction;
        const uint64_t requestId = downloadFileRequest->requestId;

        auto get_remote_file = td::td_api::make_object<td::td_api::getRemoteFile>();
        get_remote_file->remote_file_id_ = fileId;
        get_remote_file->file_type_ = nullptr;
        SendQuery(std::move(get_remote_file),
                  [this, chatId, msgId, fileId, downloadFileAction, requestId](Object object)
        {
          if (object->get_id() != td::td_api::file::ID)
          {
            ReportFileDownload(chatId, msgId, fileId, downloadFileAction, requestId);
            return;
          }

          auto file = td::move_tl_object_as<td::td_api::file>(object);
          auto deferred = std::make_shared<DeferDownloadFileRequest>();
          deferred->chatId = chatId;
          deferred->msgId = msgId;
          deferred->fileId = fileId;
          deferred->downloadId = StrUtil::NumToHex(file->id_);
          deferred->downloadFileAction = downloadFileAction;
          deferred->requestId = requestId;
          SendRequest(deferred);
        });
      }
      break;

    case DeferDownloadFileRequestType:
      {
        std::shared_ptr<DeferDownloadFileRequest> deferDownloadFileRequest =
          std::static_pointer_cast<DeferDownloadFileRequest>(p_RequestMessage);
        std::string chatId = deferDownloadFileRequest->chatId;
        std::string msgId = deferDownloadFileRequest->msgId;
        std::string fileId = deferDownloadFileRequest->fileId;
        std::string downloadId = deferDownloadFileRequest->downloadId;
        DownloadFileAction downloadFileAction = deferDownloadFileRequest->downloadFileAction;
        DownloadFile(chatId, msgId, fileId, downloadId, downloadFileAction,
                     deferDownloadFileRequest->requestId);
      }
      break;

    case SetCurrentChatRequestType:
      {
        std::shared_ptr<SetCurrentChatRequest> setCurrentChatRequest =
          std::static_pointer_cast<SetCurrentChatRequest>(p_RequestMessage);
        int64_t chatId = ChatNumber(setCurrentChatRequest->chatId);
        // Each view (connection identity in the request's high half; 0 for a classic single
        // window) keeps its current chat open. TDLib chats open/close on union transitions,
        // so one window never unsubscribes a chat still visible in another.
        const uint32_t view = (uint32_t)(setCurrentChatRequest->requestId >> 32);
        int64_t toClose = 0;
        int64_t toOpen = 0;
        ViewChatTransition(m_ViewChats, m_OpenChatRefs, view, chatId, toClose, toOpen);
        if (toClose != 0)
        {
          LOG_DEBUG("close chat %lld", toClose);
          auto close_chat = td::td_api::make_object<td::td_api::closeChat>();
          close_chat->chat_id_ = toClose;
          SendQuery(std::move(close_chat), [](Object object)
          {
            if (object->get_id() == td::td_api::error::ID)
            {
              LOG_WARNING("close chat failed");
              return;
            }
          });
        }

        if (toOpen != 0)
        {
          LOG_DEBUG("open chat %lld", toOpen);
          auto open_chat = td::td_api::make_object<td::td_api::openChat>();
          open_chat->chat_id_ = toOpen;
          SendQuery(std::move(open_chat), [](Object object)
          {
            if (object->get_id() == td::td_api::error::ID)
            {
              LOG_WARNING("open chat failed");
              return;
            }
          });
        }

        // The latest selection still drives sponsored-message requests only.
        if ((chatId != 0) && (chatId != m_CurrentChat))
        {
          m_CurrentChat = chatId;
          RequestSponsoredMessagesIfNeeded();
        }
        else if ((chatId == 0) && m_OpenChatRefs.empty())
        {
          m_CurrentChat = 0;
        }
      }
      break;

    case DeferGetSponsoredMessagesRequestType:
      {
        std::shared_ptr<DeferGetSponsoredMessagesRequest> deferGetSponsoredMessagesRequest =
          std::static_pointer_cast<DeferGetSponsoredMessagesRequest>(p_RequestMessage);
        std::string chatId = deferGetSponsoredMessagesRequest->chatId;
        GetSponsoredMessages(chatId);
      }
      break;

    case GetAvailableReactionsRequestType:
      {
        LOG_DEBUG("Get available reactions");
        std::shared_ptr<GetAvailableReactionsRequest> getAvailableReactionsRequest =
          std::static_pointer_cast<GetAvailableReactionsRequest>(p_RequestMessage);

        int64_t chatId = ChatNumber(getAvailableReactionsRequest->chatId);
        int64_t msgId = StrUtil::NumFromHex<int64_t>(getAvailableReactionsRequest->msgId);

        auto get_available_reactions = td::td_api::make_object<td::td_api::getMessageAvailableReactions>(chatId, msgId, 8 /*row_size_ 5-25*/);
        SendQuery(std::move(get_available_reactions),
                  [this, getAvailableReactionsRequest](Object object)
        {
          if (object->get_id() == td::td_api::error::ID)
          {
            std::shared_ptr<AvailableReactionsNotify> availableReactionsNotify =
              std::make_shared<AvailableReactionsNotify>(m_ProfileId);
            availableReactionsNotify->chatId = getAvailableReactionsRequest->chatId;
            availableReactionsNotify->msgId = getAvailableReactionsRequest->msgId;
            availableReactionsNotify->success = false;
            availableReactionsNotify->requestId = getAvailableReactionsRequest->requestId;
            CallMessageHandler(availableReactionsNotify);
            return;
          }

          if (object->get_id() == td::td_api::availableReactions::ID)
          {
            std::set<std::string> emojis;
            auto available_reactions_ = td::move_tl_object_as<td::td_api::availableReactions>(object);
            GetReactionsEmojis(available_reactions_, emojis);

            std::shared_ptr<AvailableReactionsNotify> availableReactionsNotify =
              std::make_shared<AvailableReactionsNotify>(m_ProfileId);
            availableReactionsNotify->chatId = getAvailableReactionsRequest->chatId;
            availableReactionsNotify->msgId = getAvailableReactionsRequest->msgId;
            availableReactionsNotify->emojis = emojis;
            availableReactionsNotify->requestId = getAvailableReactionsRequest->requestId;
            CallMessageHandler(availableReactionsNotify);
          }
        });
      }
      break;

    case SendReactionRequestType:
      {
        LOG_DEBUG("Send reaction");
        std::shared_ptr<SendReactionRequest> sendReactionRequest =
          std::static_pointer_cast<SendReactionRequest>(p_RequestMessage);

        int64_t chatId = ChatNumber(sendReactionRequest->chatId);
        int64_t msgId = StrUtil::NumFromHex<int64_t>(sendReactionRequest->msgId);
        std::string emoji = sendReactionRequest->emoji;
        std::string prevEmoji = sendReactionRequest->prevEmoji;

        if (!emoji.empty())
        {
          auto reactionTypeEmoji = td::td_api::make_object<td::td_api::reactionTypeEmoji>(emoji);
          bool is_big = false;
          bool update_recent_reactions = true;
          auto add_message_reaction = td::td_api::make_object<td::td_api::addMessageReaction>(chatId, msgId, std::move(reactionTypeEmoji),
                                                                                              is_big, update_recent_reactions);
          SendQuery(std::move(add_message_reaction),
                    [this, sendReactionRequest, emoji](Object object)
          {
            if (object->get_id() == td::td_api::error::ID)
            {
              LOG_WARNING("add message reaction error");
              return;
            }

            Reactions reactions;
            reactions.needConsolidationWithCache = true;
            reactions.replaceCount = false;
            reactions.senderEmojis[s_ReactionsSelfId] = emoji;

            std::shared_ptr<NewMessageReactionsNotify> newMessageReactionsNotify =
              std::make_shared<NewMessageReactionsNotify>(m_ProfileId);
            newMessageReactionsNotify->chatId = sendReactionRequest->chatId;
            newMessageReactionsNotify->msgId = sendReactionRequest->msgId;
            newMessageReactionsNotify->reactions = reactions;
            CallMessageHandler(newMessageReactionsNotify);

            LOG_TRACE("added reaction");
          });
        }
        else
        {
          auto reactionTypeEmoji = td::td_api::make_object<td::td_api::reactionTypeEmoji>(prevEmoji);
          auto remove_message_reaction = td::td_api::make_object<td::td_api::removeMessageReaction>(chatId, msgId, std::move(reactionTypeEmoji));
          SendQuery(std::move(remove_message_reaction),
                    [this, sendReactionRequest, emoji](Object object)
          {
            if (object->get_id() == td::td_api::error::ID)
            {
              LOG_WARNING("remove message reaction error");
              return;
            }

            Reactions reactions;
            reactions.needConsolidationWithCache = true;
            reactions.replaceCount = false;
            reactions.senderEmojis[s_ReactionsSelfId] = emoji;

            std::shared_ptr<NewMessageReactionsNotify> newMessageReactionsNotify =
              std::make_shared<NewMessageReactionsNotify>(m_ProfileId);
            newMessageReactionsNotify->chatId = sendReactionRequest->chatId;
            newMessageReactionsNotify->msgId = sendReactionRequest->msgId;
            newMessageReactionsNotify->reactions = reactions;
            CallMessageHandler(newMessageReactionsNotify);

            LOG_TRACE("removed reaction");
          });
        }
      }
      break;

    case GetUnreadReactionsRequestType:
      {
        LOG_DEBUG("Get unread reactions");
        std::shared_ptr<GetUnreadReactionsRequest> getUnreadReactionsRequest =
          std::static_pointer_cast<GetUnreadReactionsRequest>(p_RequestMessage);

        int64_t chatId = ChatNumber(getUnreadReactionsRequest->chatId);

        auto search_chat_messages = td::td_api::make_object<td::td_api::searchChatMessages>();
        search_chat_messages->chat_id_ = chatId;
        search_chat_messages->limit_ = 100;
        search_chat_messages->filter_ = td::td_api::make_object<td::td_api::searchMessagesFilterUnreadReaction>();

        SendQuery(std::move(search_chat_messages),
                  [this, chatId](Object object)
        {
          if (object->get_id() == td::td_api::error::ID) return;

          if (object->get_id() == td::td_api::foundChatMessages::ID)
          {
            auto found_chat_messages = td::move_tl_object_as<td::td_api::foundChatMessages>(object);
            auto& messages = found_chat_messages->messages_;

            std::vector<ChatMessage> chatMessages;
            for (auto it = messages.begin(); it != messages.end(); ++it)
            {
              auto message = td::move_tl_object_as<td::td_api::message>(*it);
              ChatMessage chatMessage;
              TdMessageConvert(*message, chatMessage);
              chatMessages.push_back(chatMessage);
            }

            std::shared_ptr<NewMessagesNotify> newMessagesNotify =
              std::make_shared<NewMessagesNotify>(m_ProfileId);
            newMessagesNotify->success = true;
            newMessagesNotify->chatId = StrUtil::NumToHex(chatId);
            newMessagesNotify->chatMessages = chatMessages;
            newMessagesNotify->fromMsgId = "";
            newMessagesNotify->sequence = false;
            CallMessageHandler(newMessagesNotify);
          }
        });
      }
      break;

    case FindMessageRequestType:
      {
        LOG_DEBUG("Find message");
        std::shared_ptr<FindMessageRequest> findMessageRequest =
          std::static_pointer_cast<FindMessageRequest>(p_RequestMessage);

        MessageCache::FindMessage(m_ProfileId,
                                  findMessageRequest->chatId,
                                  findMessageRequest->fromMsgId,
                                  findMessageRequest->lastMsgId,
                                  findMessageRequest->findText,
                                  findMessageRequest->findMsgId,
                                  findMessageRequest->findPinned);
      }
      break;

    case ResolveTelegramLinkRequestType:
      {
        auto request = std::static_pointer_cast<ResolveTelegramLinkRequest>(p_RequestMessage);
        auto reply = std::make_shared<ResolveTelegramLinkNotify>(m_ProfileId);
        reply->requestId = request->requestId;
        const auto done = [this, reply](Object object) {
          if (object->get_id() == td::td_api::error::ID)
            reply->error = td::td_api::move_object_as<td::td_api::error>(object)->message_;
          else if (object->get_id() == td::td_api::messageLinkInfo::ID) {
            auto info = td::td_api::move_object_as<td::td_api::messageLinkInfo>(object);
            reply->chat = std::to_string(info->chat_id_);
            if (info->topic_id_ && info->topic_id_->get_id() == td::td_api::messageTopicForum::ID)
              reply->topic = std::to_string(static_cast<const td::td_api::messageTopicForum&>(*info->topic_id_).forum_topic_id_);
            if (info->message_) reply->message = std::to_string(info->message_->id_ >> 20);
            reply->success = info->chat_id_ != 0 && info->message_ != nullptr;
            if (!reply->success) reply->error = "The linked Telegram message is unavailable.";
          } else if (object->get_id() == td::td_api::chat::ID) {
            auto chat = td::td_api::move_object_as<td::td_api::chat>(object);
            reply->chat = std::to_string(chat->id_); reply->success = chat->id_ != 0;
          }
          CallMessageHandler(reply);
        };
        if (!request->username.empty()) {
          auto query = td::td_api::make_object<td::td_api::searchPublicChat>(); query->username_ = request->username;
          SendQuery(std::move(query), done);
        } else {
          auto query = td::td_api::make_object<td::td_api::getMessageLinkInfo>(); query->url_ = request->url;
          SendQuery(std::move(query), done);
        }
      }
      break;

    case SendCallbackQueryRequestType:
      {
        auto request = std::static_pointer_cast<SendCallbackQueryRequest>(p_RequestMessage);
        auto reply = std::make_shared<CallbackQueryAnswerNotify>(m_ProfileId);
        reply->requestId = request->requestId;
        reply->chatId = request->chatId;
        reply->msgId = request->msgId;
        auto query = td::td_api::make_object<td::td_api::getCallbackQueryAnswer>(
          ChatNumber(request->chatId), StrUtil::NumFromHex<int64_t>(request->msgId),
          td::td_api::make_object<td::td_api::callbackQueryPayloadData>(request->data));
        SendQuery(std::move(query), [this, reply](Object object)
        {
          if (object->get_id() == td::td_api::error::ID)
            reply->error = td::td_api::move_object_as<td::td_api::error>(object)->message_;
          else if (object->get_id() == td::td_api::callbackQueryAnswer::ID)
          {
            auto answer = td::td_api::move_object_as<td::td_api::callbackQueryAnswer>(object);
            reply->success = true;
            reply->text = answer->text_;
            reply->showAlert = answer->show_alert_;
            reply->url = answer->url_;
          }
          CallMessageHandler(reply);
        });
      }
      break;

    case SearchMessagesRequestType:
      {
        LOG_DEBUG("Search messages");
        std::shared_ptr<SearchMessagesRequest> searchMessagesRequest =
          std::static_pointer_cast<SearchMessagesRequest>(p_RequestMessage);

        // server-side search, scoped to the forum topic when the conversation id names one
        auto search_chat_messages = td::td_api::make_object<td::td_api::searchChatMessages>();
        search_chat_messages->chat_id_ = ChatNumber(searchMessagesRequest->chatId);
        search_chat_messages->topic_id_ = TelegramForum::SendTopic(searchMessagesRequest->chatId);
        search_chat_messages->query_ = searchMessagesRequest->pinned ? "" : searchMessagesRequest->query;
        search_chat_messages->from_message_id_ = 0;
        search_chat_messages->offset_ = 0;
        search_chat_messages->limit_ = std::max(1, std::min(100, searchMessagesRequest->limit));
        if (searchMessagesRequest->pinned)
        {
          search_chat_messages->filter_ = td::td_api::make_object<td::td_api::searchMessagesFilterPinned>();
        }

        SendQuery(std::move(search_chat_messages),
                  [this, searchMessagesRequest](Object object)
        {
          std::shared_ptr<SearchMessagesNotify> searchMessagesNotify =
            std::make_shared<SearchMessagesNotify>(m_ProfileId);
          searchMessagesNotify->chatId = searchMessagesRequest->chatId;
          searchMessagesNotify->query = searchMessagesRequest->query;
          searchMessagesNotify->pinned = searchMessagesRequest->pinned;
          searchMessagesNotify->token = searchMessagesRequest->token;
          searchMessagesNotify->requestId = searchMessagesRequest->requestId;

          if (object && (object->get_id() == td::td_api::foundChatMessages::ID))
          {
            auto found_chat_messages = td::move_tl_object_as<td::td_api::foundChatMessages>(object);
            searchMessagesNotify->success = true;
            searchMessagesNotify->totalCount = found_chat_messages->total_count_;
            for (auto& message : found_chat_messages->messages_)
            {
              if (!message) continue;
              ChatMessage chatMessage;
              TdMessageConvert(*message, chatMessage);
              searchMessagesNotify->chatMessages.push_back(chatMessage);
            }
          }
          else if (object && (object->get_id() == td::td_api::error::ID))
          {
            auto error = td::move_tl_object_as<td::td_api::error>(object);
            searchMessagesNotify->error = error->message_;
          }
          else
          {
            searchMessagesNotify->error = "unexpected response";
          }

          CallMessageHandler(searchMessagesNotify);
        });
      }
      break;

    case GetGroupMembersRequestType:
      {
        std::shared_ptr<GetGroupMembersRequest> getGroupMembersRequest =
          std::static_pointer_cast<GetGroupMembersRequest>(p_RequestMessage);

        int64_t chatId = ChatNumber(getGroupMembersRequest->chatId);
        if (!IsGroup(chatId))
        {
          // A private chat has no members to mention: answer at once with none.
          auto none = std::make_shared<NewGroupMembersNotify>(m_ProfileId);
          none->requestId = getGroupMembersRequest->requestId;
          none->chatId = getGroupMembersRequest->chatId;
          CallMessageHandler(none);
          break;
        }

        auto search = td::td_api::make_object<td::td_api::searchChatMembers>(
          chatId, "" /*query*/, 200 /*limit*/, nullptr /*filter*/);

        SendQuery(std::move(search),
                  [this, getGroupMembersRequest](Object object)
        {
          if (object->get_id() != td::td_api::chatMembers::ID) return;

          auto chatMembers = td::move_tl_object_as<td::td_api::chatMembers>(object);
          auto notify = std::make_shared<NewGroupMembersNotify>(m_ProfileId);
          notify->requestId = getGroupMembersRequest->requestId;
          notify->chatId = getGroupMembersRequest->chatId;

          for (auto& member : chatMembers->members_)
          {
            if (member->member_id_->get_id() == td::td_api::messageSenderUser::ID)
            {
              auto senderUser =
                static_cast<td::td_api::messageSenderUser*>(member->member_id_.get());
              ContactInfo ci;
              ci.id = StrUtil::NumToHex(senderUser->user_id_);
              ci.name = GetContactName(senderUser->user_id_);
              ci.isSelf = IsSelf(senderUser->user_id_);
              auto username = m_Usernames.find(senderUser->user_id_);
              if (username != m_Usernames.end())
                notify->usernames[ci.id] = username->second;
              notify->contactInfos.push_back(ci);
            }
          }
          CallMessageHandler(notify);
        });
      }
      break;

    default:
      LOG_DEBUG("unknown request message %d", p_RequestMessage->GetMessageType());
      break;
  }
  // *INDENT-ON*
}

void TgChat::Impl::Init()
{
  {
    static std::mutex ctorMutex;
    std::unique_lock<std::mutex> lock(ctorMutex);

    td::Log::set_verbosity_level(Log::GetDebugEnabled() ? 5 : 1);
    const std::string logPath(m_ProfileDir + std::string("/td.log"));
    td::Log::set_file_path(logPath);
    td::Log::set_max_file_size(1024 * 1024);
    m_ClientManager = std::make_unique<td::ClientManager>();
    m_ClientId = m_ClientManager->create_client_id();
  }

  InitProxy();
}

void TgChat::Impl::InitProxy()
{
  SendQuery(td::td_api::make_object<td::td_api::getProxies>(),
            [this](Object proxiesObject)
  {
    if (!proxiesObject) return;

    if (proxiesObject->get_id() == td::td_api::error::ID) return;

    auto proxies = td::move_tl_object_as<td::td_api::addedProxies>(proxiesObject);
    if (!proxies) return;

    for (const td::td_api::object_ptr<td::td_api::addedProxy>& proxy : proxies->proxies_)
    {
      if (proxy)
      {
        const int32_t proxyId = proxy->id_;
        SendQuery(td::td_api::make_object<td::td_api::removeProxy>(proxyId),
                  [proxyId](Object object)
        {
          if (object->get_id() == td::td_api::error::ID) return;

          LOG_TRACE("removed proxy %d", proxyId);
        });
      }
    }

    const std::string proxyHost = AppConfig::GetStr("proxy_host");
    const int proxyPort = AppConfig::GetNum("proxy_port");
    if (!proxyHost.empty() && (proxyPort != 0))
    {
      const std::string proxyUser = AppConfig::GetStr("proxy_user");
      const std::string proxyPass = AppConfig::GetStr("proxy_pass");
      const bool proxyEnable = true;
      auto proxyType = (!proxyUser.empty()) ? td::make_tl_object<td::td_api::proxyTypeSocks5>(proxyUser, proxyPass)
                                            : td::td_api::make_object<td::td_api::proxyTypeSocks5>();
      SendQuery(td::td_api::make_object<td::td_api::addProxy>(
                  td::td_api::make_object<td::td_api::proxy>(proxyHost, proxyPort, std::move(proxyType)), proxyEnable,
                  std::string()),
                [](Object object)
      {
        if (object->get_id() == td::td_api::error::ID)
        {
          auto error = td::move_tl_object_as<td::td_api::error>(object);
          LOG_WARNING("add proxy error \"%s\"", to_string(error).c_str());
          return;
        }

        LOG_TRACE("added proxy");
      });
    }
  });
}

void TgChat::Impl::InitConfig()
{
  const std::map<std::string, std::string> defaultConfig =
  {
    { "profile_display_name", "" },
    { "local_key", "" },
    { "markdown_enabled", "1" },
    { "markdown_version", "1" },
  };
  const std::string configPath(m_ProfileDir + std::string("/telegram.conf"));
  m_Config = Config(configPath, defaultConfig);
}

void TgChat::Impl::Cleanup()
{
  SendQuery(td::td_api::make_object<td::td_api::close>(), { });
  m_ClientManager.reset();
}

void TgChat::Impl::CleanupConfig()
{
  m_Config.Save();
}

void TgChat::Impl::ProcessService()
{
  while (m_Running)
  {
    auto response = m_ClientManager->receive(0.1);
    if (response.object)
    {
      ProcessResponse(std::move(response));
    }
  }
}

void TgChat::Impl::ProcessResponse(td::ClientManager::Response response)
{
  if (!response.object) return;

  if (response.request_id == 0) return ProcessUpdate(std::move(response.object));

  std::unique_lock<std::mutex> lock(m_HandlersMutex);
  auto handler = m_Handlers.extract(response.request_id);
  lock.unlock();
  if (!handler.empty())
  {
    std::function<void(Object)> handlerFunction = std::move(handler.mapped());
    handlerFunction(std::move(response.object));
  }
}

void TgChat::Impl::ProcessUpdate(td::td_api::object_ptr<td::td_api::Object> update)
{
  // *INDENT-OFF*
  td::td_api::downcast_call(*update, overloaded(
  [this](td::td_api::updateAuthorizationState& update_authorization_state)
  {
    LOG_TRACE("auth update");

    m_AuthorizationState = std::move(update_authorization_state.authorization_state_);
    OnAuthStateUpdate();
  },
  [this](td::td_api::updateNewChat& update_new_chat)
  {
    LOG_TRACE("new chat update");

    for (const auto& position : update_new_chat.chat_->positions_)
      if (position && position->list_ && (position->list_->get_id() == td::td_api::chatListMain::ID))
        SetMainListMember(update_new_chat.chat_->id_, position->order_ != 0);

    const int64_t contactId = update_new_chat.chat_->id_;
    // PCL-2294: the chat's kind and own mute setting, so its effective mute is right before its details are read.
    if (const auto* type = update_new_chat.chat_->type_.get())
    {
      auto& counts = m_Counts[{contactId, 0}];
      const auto id = type->get_id();
      counts.scope = (id == td::td_api::chatTypePrivate::ID || id == td::td_api::chatTypeSecret::ID) ? 0 :
        id == td::td_api::chatTypeBasicGroup::ID ? 1 :
        id == td::td_api::chatTypeSupergroup::ID ? (static_cast<const td::td_api::chatTypeSupergroup&>(*type).is_channel_ ? 2 : 1) : -1;
      CountSettings(counts, update_new_chat.chat_->notification_settings_.get());
    }
    ContactInfo contactInfo;
    contactInfo.id = StrUtil::NumToHex(contactId);
    contactInfo.name = update_new_chat.chat_->title_;
    contactInfo.phone = m_ContactInfos[contactId].phone;
    contactInfo.isSelf = IsSelf(contactId);
    m_ContactInfos[contactId] = contactInfo;

    std::shared_ptr<NewContactsNotify> newContactsNotify =
      std::make_shared<NewContactsNotify>(m_ProfileId);
    newContactsNotify->contactInfos = std::vector<ContactInfo>({ contactInfo });
    CallMessageHandler(newContactsNotify);
  },
  [this](td::td_api::updateChatTitle& update_chat_title)
  {
    LOG_TRACE("chat title update");

    const int64_t contactId = update_chat_title.chat_id_;
    ContactInfo contactInfo;
    contactInfo.id = StrUtil::NumToHex(contactId);
    contactInfo.name = update_chat_title.title_;
    contactInfo.phone = m_ContactInfos[contactId].phone;
    contactInfo.isSelf = IsSelf(contactId);
    m_ContactInfos[contactId] = contactInfo;

    std::shared_ptr<NewContactsNotify> newContactsNotify =
      std::make_shared<NewContactsNotify>(m_ProfileId);
    newContactsNotify->contactInfos = std::vector<ContactInfo>({ contactInfo });
    CallMessageHandler(newContactsNotify);
  },
  [this](td::td_api::updateUser& update_user)
  {
    LOG_TRACE("user update");

    td::td_api::object_ptr<td::td_api::user> user = std::move(update_user.user_);

    const int64_t contactId = user->id_;
    ContactInfo contactInfo;
    contactInfo.id = StrUtil::NumToHex(contactId);
    contactInfo.name =
      user->first_name_ + (user->last_name_.empty() ? "" : " " + user->last_name_);;
    contactInfo.phone = user->phone_number_;
    contactInfo.isSelf = IsSelf(contactId);
    m_ContactInfos[contactId] = contactInfo;
    if (user->type_ && user->type_->get_id() == td::td_api::userTypeBot::ID)
      m_BotUserIds.insert(contactId);
    else
      m_BotUserIds.erase(contactId);
    if (user->usernames_ && !user->usernames_->active_usernames_.empty())
      m_Usernames[contactId] = user->usernames_->active_usernames_.front();
    else
      m_Usernames.erase(contactId);

    std::shared_ptr<NewContactsNotify> newContactsNotify =
      std::make_shared<NewContactsNotify>(m_ProfileId);
    newContactsNotify->contactInfos = std::vector<ContactInfo>({ contactInfo });
    CallMessageHandler(newContactsNotify);
  },
  [this](td::td_api::updateNewMessage& update_new_message)
  {
    LOG_TRACE("new msg update");

    auto message = td::move_tl_object_as<td::td_api::message>(update_new_message.message_);
    // Only a supergroup's or channel's missed messages are replayed when a list loads; a message dated before this run
    // there is not live. Any other chat's new message is live, as in 0.1.44.
    const bool replayable = message->chat_id_ <= -1000000000000ll;
    if (!replayable || (message->date_ >= m_RunStart)) m_LiveMessageChats.insert(message->chat_id_);
    if (m_IncludeForumTopics && OwnOn()) OwnFromMessage(*message);
    if (!MayMakeRow(message->chat_id_)) return;

    ChatMessage chatMessage;
    TdMessageConvert(*message, chatMessage);

    bool isPending = (message->sending_state_ != nullptr);
    if (!isPending) // ignore pending messages as their ids change once sent
    {
      std::vector<ChatMessage> chatMessages;
      chatMessages.push_back(chatMessage);

      std::shared_ptr<NewMessagesNotify> newMessagesNotify =
        std::make_shared<NewMessagesNotify>(m_ProfileId);
      newMessagesNotify->success = true;
      newMessagesNotify->chatId = MessageChatId(*message);
      newMessagesNotify->chatMessages = chatMessages;
      newMessagesNotify->cached = false;
      newMessagesNotify->sequence = true;
      CallMessageHandler(newMessagesNotify);
    }
  },
  [this](td::td_api::updateMessageSendFailed& update)
  {
    auto failed = std::make_shared<SendMessageNotify>(m_ProfileId);
    failed->success = false;
    failed->chatId = MessageChatId(*update.message_);
    TdMessageConvert(*update.message_, failed->chatMessage);
    failed->requestId = TakePendingSend(update.message_->chat_id_, update.old_message_id_);
    CallMessageHandler(failed);
  },
  [this](td::td_api::updateMessageSendSucceeded& update_message_send_succeeded)
  {
    const uint64_t requestId = TakePendingSend(update_message_send_succeeded.message_->chat_id_,
                    update_message_send_succeeded.old_message_id_);
    if (m_IncludeForumTopics && OwnOn()) OwnFromMessage(*update_message_send_succeeded.message_);
    // TDLib replaces the local pending id with a permanent server id. History
    // may have exposed that pending id before the send completed.
    auto removed = std::make_shared<DeleteMessageNotify>(m_ProfileId);
    removed->success = true;
    removed->chatId = MessageChatId(*update_message_send_succeeded.message_);
    removed->msgId = StrUtil::NumToHex(update_message_send_succeeded.old_message_id_);
    removed->isOutgoing = true;
    CallMessageHandler(removed);

    LOG_TRACE("msg send update");

    auto message =
      td::move_tl_object_as<td::td_api::message>(update_message_send_succeeded.message_);
    ChatMessage chatMessage;
    TdMessageConvert(*message, chatMessage);

    std::vector<ChatMessage> chatMessages;
    chatMessages.push_back(chatMessage);

    std::shared_ptr<NewMessagesNotify> newMessagesNotify =
      std::make_shared<NewMessagesNotify>(m_ProfileId);
    newMessagesNotify->success = true;
    newMessagesNotify->chatId = MessageChatId(*message);
    newMessagesNotify->chatMessages = chatMessages;
    newMessagesNotify->cached = false;
    newMessagesNotify->sequence = true;
    CallMessageHandler(newMessagesNotify);
    if (requestId != 0)
    {
      auto sent = std::make_shared<SendMessageNotify>(m_ProfileId);
      sent->success = true;
      sent->requestId = requestId;
      sent->chatId = MessageChatId(*message);
      sent->chatMessage = chatMessage;
      CallMessageHandler(sent);
    }
  },
  [this](td::td_api::updateChatAction& user_chat_action)
  {
    LOG_TRACE("user chat action update");

    int64_t chatId = user_chat_action.chat_id_;

    if (user_chat_action.sender_id_->get_id() == td::td_api::messageSenderUser::ID)
    {
      auto& message_sender_user =
        static_cast<const td::td_api::messageSenderUser&>(*user_chat_action.sender_id_);
      int64_t userId = message_sender_user.user_id_;

      bool isTyping = false;

      if (user_chat_action.action_->get_id() == td::td_api::chatActionTyping::ID)
      {
        LOG_TRACE("user %d in chat %d is typing", userId, chatId);
        isTyping = true;
      }
      else
      {
        LOG_TRACE("user %d in chat %d is not typing", userId, chatId);
      }

      std::shared_ptr<ReceiveTypingNotify> receiveTypingNotify =
        std::make_shared<ReceiveTypingNotify>(m_ProfileId);
      receiveTypingNotify->chatId = TelegramForum::ActionConversation(user_chat_action, m_IncludeForumTopics);
      receiveTypingNotify->userId = StrUtil::NumToHex(userId);
      receiveTypingNotify->isTyping = isTyping;
      CallMessageHandler(receiveTypingNotify);
    }
  },
  [this](td::td_api::updateUserStatus& user_status)
  {
    LOG_TRACE("user status update");

    ProcessStatusUpdate(user_status.user_id_, std::move(user_status.status_));
  },
  [this](td::td_api::updateChatReadOutbox& chat_read_outbox)
  {
    LOG_TRACE("chat read outbox update");

    UpdateLastReadOutboxMessage(chat_read_outbox.chat_id_, chat_read_outbox.last_read_outbox_message_id_);
  },
  [this](td::td_api::updateChatReadInbox& chat_read_inbox)
  {
    LOG_TRACE("chat read inbox update");

    UpdateLastReadInboxMessage(chat_read_inbox.chat_id_, chat_read_inbox.last_read_inbox_message_id_);
    // PCL-2294: the chat's unread count.
    const auto counts = m_Counts.find({chat_read_inbox.chat_id_, 0});
    if (counts != m_Counts.end() && counts->second.known && counts->second.unread != chat_read_inbox.unread_count_)
    {
      counts->second.unread = chat_read_inbox.unread_count_;
      CountSend(chat_read_inbox.chat_id_, 0, 0);
    }
  },
  [this](td::td_api::updateChatUnreadMentionCount& update)
  {
    // PCL-2294: the chat's unread mention count, which moves when a mention arrives or is read.
    CountChatMentions(update.chat_id_, update.unread_mention_count_);
  },
  [this](td::td_api::updateMessageMentionRead& update)
  {
    // PCL-2294: a mention was read; the update carries the chat's new count.
    CountChatMentions(update.chat_id_, update.unread_mention_count_);
  },
  [this](td::td_api::updateDeleteMessages& delete_messages)
  {
    if (!delete_messages.is_permanent_ || delete_messages.from_cache_) return;

    LOG_TRACE("delete messages update");

    if (!MayMakeRow(delete_messages.chat_id_)) return;

    std::string chatId = StrUtil::NumToHex(delete_messages.chat_id_);
    std::vector<std::int64_t> msgIds = delete_messages.message_ids_;
    for (const auto& msgId : msgIds)
    {
#ifdef CUSTOM_MESSAGE_DELETE_SUPPORT
      static const int messageDelete = AppConfig::GetNum("message_delete");
#else
      static const int messageDelete = MessageDeleteErase;
#endif

      if ((messageDelete == MessageDeleteReplace) || (messageDelete == MessageDeletePrefix))
      {
        std::vector<ChatMessage> chatMessages;
        if (MessageCache::GetOneMessage(m_ProfileId, chatId, StrUtil::NumToHex(msgId), chatMessages))
        {
          ChatMessage chatMessage = chatMessages.front();
          chatMessage.isRead = true;
          chatMessage.isDeleted = true;

          if (messageDelete == MessageDeleteReplace)
          {
            chatMessage.text = std::string("[This message was deleted]");
            chatMessage.fileInfo.clear();
            chatMessage.richText.clear(); // no stale ranges over the replacement text
          }
          else // MessageDeletePrefix
          {
            if (!StrUtil::StartsWith(chatMessage.text, "[This message was deleted]"))
            {
              chatMessage.text = std::string("[This message was deleted]\n") + chatMessage.text;
            }
          }

          std::shared_ptr<NewMessagesNotify> newMessagesNotify =
            std::make_shared<NewMessagesNotify>(m_ProfileId);
          newMessagesNotify->success = true;
          newMessagesNotify->chatId = chatId;
          newMessagesNotify->chatMessages = std::vector<ChatMessage>({ chatMessage });
          newMessagesNotify->cached = false;
          newMessagesNotify->sequence = true;
          CallMessageHandler(newMessagesNotify);
        }
      }
      else // (messageDelete == MessageDeleteErase)
      {
        std::shared_ptr<DeleteMessageNotify> deleteMessageNotify =
          std::make_shared<DeleteMessageNotify>(m_ProfileId);
        deleteMessageNotify->success = true;
        deleteMessageNotify->chatId = chatId;
        deleteMessageNotify->msgId = StrUtil::NumToHex(msgId);
        CallMessageHandler(deleteMessageNotify);
      }
    }
  },
  [this](td::td_api::updateConnectionState& connection_state)
  {
    if (!connection_state.state_) return;
    // PCL-2436: the first ready connection lets the own-topics searches run. A later one checks every forum read this
    // run for messages that arrived meanwhile, but only when the connection was lost since (waiting for the network,
    // connecting, or connecting to a proxy): Telegram's own "updating" between two ready states is not a loss, and a
    // check on each of those sent a search to nearly every forum every few minutes (PCL-2436 comment e72c6d61).
    const auto state = connection_state.state_->get_id();
    const bool ready = state == td::td_api::connectionStateReady::ID;
    if (state == td::td_api::connectionStateWaitingForNetwork::ID || state == td::td_api::connectionStateConnecting::ID ||
        state == td::td_api::connectionStateConnectingToProxy::ID)
      m_OwnLost = true;
    if (ready && !m_OwnReady)
    {
      m_OwnReady = true;
      if (m_OwnWasReady && m_OwnLost)
      {
        OWN_PROOF("reconnect");
        for (auto chat : m_OwnStarted) OwnCheck(chat);
      }
      m_OwnWasReady = true;
      m_OwnLost = false;
      OwnPump();
    }
    else if (!ready) m_OwnReady = false;

    if (connection_state.state_->get_id() == td::td_api::connectionStateWaitingForNetwork::ID)
    {
      LOG_TRACE("update connectionStateWaitingForNetwork");
    }
    else if (connection_state.state_->get_id() == td::td_api::connectionStateConnectingToProxy::ID)
    {
      LOG_TRACE("update connectionStateConnectingToProxy");
    }
    else if (connection_state.state_->get_id() == td::td_api::connectionStateConnecting::ID)
    {
      LOG_TRACE("update connectionStateConnecting");
      Status::Clear(m_ProfileId, Status::FlagOnline);
    }
    else if (connection_state.state_->get_id() == td::td_api::connectionStateUpdating::ID)
    {
      LOG_TRACE("update connectionStateUpdating");
    }
    else if (connection_state.state_->get_id() == td::td_api::connectionStateReady::ID)
    {
      LOG_TRACE("update connectionStateReady");
      m_WasOnline = true; // set flag indicating we have been online at some point
      Status::Set(m_ProfileId, Status::FlagOnline);
      Status::Clear(m_ProfileId, Status::FlagConnecting);
    }
  },
  [this](td::td_api::updateMessageContent& update_message_content)
  {
    LOG_TRACE("update message content");

    if (!MayMakeRow(update_message_content.chat_id_)) return;
    int64_t chatId = update_message_content.chat_id_;
    int64_t msgId = update_message_content.message_id_;

    std::shared_ptr<GetMessageRequest> getMessageRequest =
      std::make_shared<GetMessageRequest>();
    getMessageRequest->chatId = StrUtil::NumToHex(chatId);
    getMessageRequest->msgId = StrUtil::NumToHex(msgId);
    getMessageRequest->cached = false;
    SendRequest(getMessageRequest);
  },
  [this](td::td_api::updateMessageEdited& update_message_edited)
  {
    LOG_TRACE("update message edited");

    if (!MayMakeRow(update_message_edited.chat_id_)) return;
    int64_t chatId = update_message_edited.chat_id_;
    int64_t msgId = update_message_edited.message_id_;

    std::shared_ptr<GetMessageRequest> getMessageRequest =
      std::make_shared<GetMessageRequest>();
    getMessageRequest->chatId = StrUtil::NumToHex(chatId);
    getMessageRequest->msgId = StrUtil::NumToHex(msgId);
    getMessageRequest->cached = false;
    SendRequest(getMessageRequest);
  },
  [this](td::td_api::updateMessageIsPinned& update_message_is_pinned)
  {
    LOG_TRACE("update message is pinned");

    std::shared_ptr<NewMessageIsPinnedNotify> newMessageIsPinnedNotify =
      std::make_shared<NewMessageIsPinnedNotify>(m_ProfileId);
    newMessageIsPinnedNotify->chatId = StrUtil::NumToHex(update_message_is_pinned.chat_id_);
    newMessageIsPinnedNotify->msgId = StrUtil::NumToHex(update_message_is_pinned.message_id_);
    newMessageIsPinnedNotify->isPinned = update_message_is_pinned.is_pinned_;
    CallMessageHandler(newMessageIsPinnedNotify);
  },
  [this](td::td_api::updateChatFolders& update_chat_folders)
  {
    LOG_TRACE("update chat folders");

    // A folder's chats are asked for once, when its number first appears; after that TDLib reports each chat that
    // joins or leaves it as updateChatPosition on its list. A later update only renames or drops folders.
    std::vector<std::pair<int32_t, std::string>> folders;
    std::vector<int32_t> added;
    for (const auto& info : update_chat_folders.chat_folders_)
    {
      folders.push_back(std::make_pair(info->id_, info->name_->text_->text_));
      if (!m_ChatFolderChats.count(info->id_))
      {
        m_ChatFolderChats[info->id_];
        m_LoadingChatFolders.insert(info->id_);
        added.push_back(info->id_);
      }
    }
    for (auto it = m_ChatFolderChats.begin(); it != m_ChatFolderChats.end();)
    {
      const int32_t id = it->first;
      const bool kept = std::any_of(folders.begin(), folders.end(), [id](const std::pair<int32_t, std::string>& f) { return f.first == id; });
      it = kept ? std::next(it) : m_ChatFolderChats.erase(it);
    }
    m_ChatFolders = folders;
    CallMessageHandler(ChatFoldersState(0));

    for (const int32_t folderId : added)
    {
      int32_t limit = std::numeric_limits<int32_t>::max(); // no limit
      SendQuery(td::td_api::make_object<td::td_api::getChats>(td::td_api::make_object<td::td_api::chatListFolder>(folderId), limit),
                [this, folderId](Object object)
      {
        m_LoadingChatFolders.erase(folderId);
        if (object->get_id() == td::td_api::error::ID)
        {
          LOG_WARNING("get chats of folder %d failed", folderId);
          return;
        }

        auto chats = td::move_tl_object_as<td::td_api::chats>(object);
        auto folder = m_ChatFolderChats.find(folderId);
        if (folder == m_ChatFolderChats.end()) return; // dropped while it loaded

        folder->second = std::set<int64_t>(chats->chat_ids_.begin(), chats->chat_ids_.end());
        CallMessageHandler(ChatFoldersState(0));
      });
    }
  },
  [this](td::td_api::updateChatPosition& update_chat_position)
  {
    LOG_TRACE("update chat position");

    auto position = td::move_tl_object_as<td::td_api::chatPosition>(update_chat_position.position_);
    if (position)
    {
      auto chatList = td::move_tl_object_as<td::td_api::ChatList>(position->list_);
      if (chatList && (chatList->get_id() == td::td_api::chatListMain::ID))
      {
        std::string chatId = StrUtil::NumToHex(update_chat_position.chat_id_);
        SetMainListMember(update_chat_position.chat_id_, position->order_ != 0);
        if (position->order_ == 0)
        {
          // position 0 indicates removal
          LOG_TRACE("delete chat notify %s", chatId.c_str());

          std::shared_ptr<DeleteChatNotify> deleteChatNotify =
            std::make_shared<DeleteChatNotify>(m_ProfileId);
          deleteChatNotify->success = true;
          deleteChatNotify->chatId = chatId;
          CallMessageHandler(deleteChatNotify);
        }
        else
        {
          bool isPinned = position->is_pinned_;
          LOG_TRACE("update pin notify %s %d", chatId.c_str(), isPinned);

          std::shared_ptr<UpdatePinNotify> updatePinNotify =
            std::make_shared<UpdatePinNotify>(m_ProfileId);
          updatePinNotify->success = true;
          updatePinNotify->chatId = chatId;
          updatePinNotify->isPinned = isPinned;
          updatePinNotify->timePinned = position->order_;
          CallMessageHandler(updatePinNotify);

          // chat appearing in main list means it's unarchived
          bool isArchived = false;
          LOG_TRACE("update archived notify %s %d", chatId.c_str(), isArchived);

          std::shared_ptr<UpdateArchivedNotify> updateArchivedNotify =
            std::make_shared<UpdateArchivedNotify>(m_ProfileId);
          updateArchivedNotify->success = true;
          updateArchivedNotify->chatId = chatId;
          updateArchivedNotify->isArchived = isArchived;
          CallMessageHandler(updateArchivedNotify);
        }
      }
      else if (chatList && (chatList->get_id() == td::td_api::chatListFolder::ID))
      {
        // order 0: the chat left the folder
        const int32_t folderId = static_cast<const td::td_api::chatListFolder&>(*chatList).chat_folder_id_;
        SetChatFolderMember(update_chat_position.chat_id_, folderId, position->order_ != 0);
      }
      else if (chatList && (chatList->get_id() == td::td_api::chatListArchive::ID))
      {
        std::string chatId = StrUtil::NumToHex(update_chat_position.chat_id_);
        bool isArchived = (position->order_ > 0);
        LOG_TRACE("update archived notify %s %d", chatId.c_str(), isArchived);

        std::shared_ptr<UpdateArchivedNotify> updateArchivedNotify =
          std::make_shared<UpdateArchivedNotify>(m_ProfileId);
        updateArchivedNotify->success = true;
        updateArchivedNotify->chatId = chatId;
        updateArchivedNotify->isArchived = isArchived;
        CallMessageHandler(updateArchivedNotify);
      }
    }
  },
  [this](td::td_api::updateChatNotificationSettings& update_chat_notification_settings)
  {
    LOG_TRACE("update chat notification settings");

    auto notification_settings_ =
      td::move_tl_object_as<td::td_api::chatNotificationSettings>(update_chat_notification_settings.notification_settings_);
    if (notification_settings_)
    {
      // PCL-2294: the chat's own setting is kept, and its effective mute, computed once with Telegram's default for its
      // kind when it uses the default, goes to the message cache here and to the windows in the counts.
      const int64_t chat = update_chat_notification_settings.chat_id_;
      CountSettings(m_Counts[{chat, 0}], notification_settings_.get());
      CountMuteChanged(chat);
    }
  },
  [this](td::td_api::updateMessageInteractionInfo& update_message_interaction_info)
  {
    LOG_TRACE("update message interaction info");

    std::string chatId = StrUtil::NumToHex(update_message_interaction_info.chat_id_);
    std::string msgId = StrUtil::NumToHex(update_message_interaction_info.message_id_);

    std::shared_ptr<NewMessageReactionsNotify> newMessageReactionsNotify =
      std::make_shared<NewMessageReactionsNotify>(m_ProfileId);

    newMessageReactionsNotify->chatId = chatId;
    newMessageReactionsNotify->msgId = msgId;

    auto interactionInfo = td::move_tl_object_as<td::td_api::messageInteractionInfo>(update_message_interaction_info.interaction_info_);
    if (interactionInfo)
    {
      GetMsgReactions(interactionInfo, newMessageReactionsNotify->reactions);

      std::shared_ptr<MarkMessageReadRequest> markMessageReadRequest =
        std::make_shared<MarkMessageReadRequest>();
      markMessageReadRequest->chatId = chatId;
      markMessageReadRequest->readAllReactions = true;
      SendRequest(markMessageReadRequest);
    }
    else
    {
      newMessageReactionsNotify->reactions.needConsolidationWithCache = true;
      newMessageReactionsNotify->reactions.replaceCount = true;
    }

    if (MayMakeRow(update_message_interaction_info.chat_id_)) CallMessageHandler(newMessageReactionsNotify);
  },
  [this](td::td_api::updateChatUnreadReactionCount& update_chat_unread_reaction_count)
  {
    LOG_TRACE("update chat unread reaction count");

    // @todo: consider only fetching for current chat, and/or when switching chat.
    int64_t chatId = update_chat_unread_reaction_count.chat_id_;
    if (!MayMakeRow(chatId)) return;

    std::shared_ptr<GetUnreadReactionsRequest> getUnreadReactionsRequest =
      std::make_shared<GetUnreadReactionsRequest>();
    getUnreadReactionsRequest->chatId = StrUtil::NumToHex(chatId);
    SendRequest(getUnreadReactionsRequest);
  },
  [](td::td_api::updateMessageUnreadReactions&)
  {
    LOG_TRACE("update message unread reactions");
  },
  [](td::td_api::updateRecentStickers&)
  {
    LOG_TRACE("update recent stickers");
  },
  [](td::td_api::updateFavoriteStickers&)
  {
    LOG_TRACE("update favorite stickers");
  },
  [](td::td_api::updateInstalledStickerSets&)
  {
    LOG_TRACE("update installed sticker sets");
  },
  [](td::td_api::updateTrendingStickerSets&)
  {
    LOG_TRACE("update trending sticker sets");
  },
  [](td::td_api::updateOption&)
  {
    LOG_TRACE("update option");
  },
  [this](td::td_api::updateScopeNotificationSettings& update)
  {
    LOG_TRACE("update scope notification settings");
    // PCL-2294: Telegram's default mute for one kind of chat.
    if (!update.scope_ || !update.notification_settings_) return;
    const auto id = update.scope_->get_id();
    const int32_t scope = id == td::td_api::notificationSettingsScopePrivateChats::ID ? 0 :
      id == td::td_api::notificationSettingsScopeGroupChats::ID ? 1 :
      id == td::td_api::notificationSettingsScopeChannelChats::ID ? 2 : -1;
    if (scope >= 0) CountScopeMuted(scope, update.notification_settings_->mute_for_ > 0);
  },
  [](td::td_api::updateUnreadChatCount&)
  {
    LOG_TRACE("update unread chat count");
  },
  [](td::td_api::updateHavePendingNotifications&)
  {
    LOG_TRACE("update have pending notifications");
  },
  [this](td::td_api::updateChatLastMessage& update)
  {
    // Loading a folder's list that names chats outside the main list makes TDLib load the archive and send this
    // update for each archived chat it learns of (PCL-2239). Only a chat that may make a row is fetched; for a live
    // message TDLib sends updateNewMessage first (td MessagesManager.cpp 11953, 11993).
    const bool inMainList = std::any_of(update.positions_.begin(), update.positions_.end(),
                                        [](const td::td_api::object_ptr<td::td_api::chatPosition>& position)
    {
      return position && position->list_ && (position->list_->get_id() == td::td_api::chatListMain::ID) &&
             (position->order_ != 0);
    });
    SetMainListMember(update.chat_id_, inMainList);
    if (update.last_message_ && m_ForumNewest.count(update.chat_id_) && !update.last_message_->sending_state_)
      m_ForumNewest[update.chat_id_] = std::max(m_ForumNewest[update.chat_id_], update.last_message_->id_);
    if (m_IncludeForumTopics && MayMakeRow(update.chat_id_)) {
      auto request = std::make_shared<DeferGetChatDetailsRequest>();
      request->chatIds = {StrUtil::NumToHex(update.chat_id_)};
      SendRequest(request);
    }
  },
  [](td::td_api::updateDiceEmojis&)
  {
    LOG_TRACE("update dice emojis");
  },
  [this](td::td_api::updateForumTopic& update)
  {
    // PCL-2436: a topic with an unread mention or reply of the account is its own.
    if (m_IncludeForumTopics && OwnOn() && update.unread_mention_count_ > 0) OwnMark(update.chat_id_, update.forum_topic_id_, "unread mention count");
    // PCL-2294: the topic's mention count and mute. The update has no unread count, so when the topic's read mark moved
    // its unread count is asked once; a new message's count comes with the forum's topics, read again on each message.
    const int64_t chat = update.chat_id_;
    const int32_t topic = update.forum_topic_id_;
    const auto found = m_Counts.find({chat, topic});
    if (found == m_Counts.end() || !found->second.known) return;
    auto& counts = found->second;
    CountSettings(counts, update.notification_settings_.get());
    const bool moved = CountMentions(chat, topic, update.unread_mention_count_) || CountMuted(chat, topic) != counts.sentMuted;
    if (counts.readInbox == update.last_read_inbox_message_id_)
    {
      if (moved) CountSend(chat, topic, 0);
      return;
    }
    counts.readInbox = update.last_read_inbox_message_id_;
    CountTopicRead(chat, topic);
  },
  [this](td::td_api::updateForumTopicInfo& update)
  {
    if (m_IncludeForumTopics && update.info_ && MayMakeRow(update.info_->chat_id_)) FetchForumTopics(update.info_->chat_id_, GetContactName(update.info_->chat_id_));
  },
  [this](td::td_api::updateSupergroup& update)
  {
    if (update.supergroup_ && update.supergroup_->is_forum_) {
      auto id = update.supergroup_->id_;
      m_ForumSupergroups.insert(id);
      auto found = m_SupergroupChats.find(id);
      if (m_IncludeForumTopics && found != m_SupergroupChats.end()) FetchForumTopics(found->second, GetContactName(found->second));
    }
  },
  [](td::td_api::updateChatTheme&)
  {
    LOG_TRACE("update chat theme");
  },
  [](td::td_api::updateUnreadMessageCount&)
  {
    LOG_TRACE("update unread message count");
  },
  [](td::td_api::updateAnimationSearchParameters&)
  {
    LOG_TRACE("update animation search parameters");
  },
  [](td::td_api::updateBasicGroup&)
  {
    LOG_TRACE("update basic group");
  },
  [](td::td_api::updateSavedAnimations&)
  {
    LOG_TRACE("update saved animations");
  },
  [](td::td_api::updateFile&)
  {
    LOG_TRACE("update file");
  },
  [](auto& anyupdate)
  {
    LOG_TRACE("other update %d", anyupdate.ID);
  }
  ));
  // *INDENT-ON*
}

void TgChat::Impl::ProcessStatusUpdate(int64_t p_UserId,
                                       td::td_api::object_ptr<td::td_api::UserStatus> p_Status)
{
  if (!p_Status) return;

  if (IsGroup(p_UserId) || IsSelf(p_UserId)) return;

  bool isOnline = false;
  int64_t timeSeen = TimeSeenNone;
  std::int32_t statusId = p_Status->get_id();
  switch (statusId)
  {
    case td::td_api::userStatusOnline::ID:
      isOnline = true;
      break;

    case td::td_api::userStatusLastMonth::ID:
      timeSeen = TimeSeenLastMonth;
      break;

    case td::td_api::userStatusLastWeek::ID:
      timeSeen = TimeSeenLastWeek;
      break;

    case td::td_api::userStatusOffline::ID:
      {
        auto& user_status_offline =
          static_cast<const td::td_api::userStatusOffline&>(*p_Status);
        timeSeen = static_cast<int64_t>(user_status_offline.was_online_) * 1000;
      }
      break;

    case td::td_api::userStatusEmpty::ID:
      break;

    case td::td_api::userStatusRecently::ID:
      break;

    default:
      break;
  }

  std::shared_ptr<ReceiveStatusNotify> receiveStatusNotify =
    std::make_shared<ReceiveStatusNotify>(m_ProfileId);
  receiveStatusNotify->userId = StrUtil::NumToHex(p_UserId);
  receiveStatusNotify->isOnline = isOnline;
  receiveStatusNotify->timeSeen = timeSeen;
  CallMessageHandler(receiveStatusNotify);
}

std::function<void(TgChat::Impl::Object)> TgChat::Impl::CreateAuthQueryHandler()
{
  return [this, id = m_AuthQueryId](Object object)
  {
    if (id == m_AuthQueryId)
    {
      CheckAuthError(std::move(object));
    }
  };
}

void TgChat::Impl::OnAuthStateUpdate()
{
  m_AuthQueryId++;
  // *INDENT-OFF*
  td::td_api::downcast_call(*m_AuthorizationState, overloaded(
  [this](td::td_api::authorizationStateReady&)
  {
    LOG_DEBUG("auth ready");
    m_Authorized = true;
    m_WasAuthorized = true;
    if (m_IsSetup)
    {
      m_Running = false;
    }
    else
    {
      if (m_IsReinit)
      {
        SetProtocolUiControl(false);
      }

      SendQuery(td::td_api::make_object<td::td_api::getMe>(),
      [this](Object object)
      {
        if (object->get_id() == td::td_api::error::ID) return;

        auto user_ = td::move_tl_object_as<td::td_api::user>(object);
        m_SelfUserId = user_->id_;
        OwnPump();

        if (m_ContactInfos.count(m_SelfUserId))
        {
          // notify of (self) contact again, now that self user id is known
          m_ContactInfos[m_SelfUserId].isSelf = true;
          m_ContactInfos[m_SelfUserId].phone = user_->phone_number_;
          std::shared_ptr<NewContactsNotify> newContactsNotify =
            std::make_shared<NewContactsNotify>(m_ProfileId);
          newContactsNotify->contactInfos =
            std::vector<ContactInfo>({ m_ContactInfos[m_SelfUserId] });
          CallMessageHandler(newContactsNotify);
        }
      });

      // PCL-2294: Telegram's default mute for each kind of chat, for a chat that uses the default; kept current from
      // updateScopeNotificationSettings.
      for (int32_t scope = 0; scope < 3; ++scope)
      {
        td::td_api::object_ptr<td::td_api::NotificationSettingsScope> which;
        if (scope == 0) which = td::td_api::make_object<td::td_api::notificationSettingsScopePrivateChats>();
        else if (scope == 1) which = td::td_api::make_object<td::td_api::notificationSettingsScopeGroupChats>();
        else which = td::td_api::make_object<td::td_api::notificationSettingsScopeChannelChats>();
        SendQuery(td::td_api::make_object<td::td_api::getScopeNotificationSettings>(std::move(which)), [this, scope](Object object)
        {
          if (object->get_id() != td::td_api::scopeNotificationSettings::ID) return;
          const auto settings = td::move_tl_object_as<td::td_api::scopeNotificationSettings>(object);
          CountScopeMuted(scope, settings->mute_for_ > 0);
        });
      }

      std::shared_ptr<ConnectNotify> connectNotify = std::make_shared<ConnectNotify>(m_ProfileId);
      connectNotify->success = true;

      std::shared_ptr<DeferNotifyRequest> deferNotifyRequest =
        std::make_shared<DeferNotifyRequest>();
      deferNotifyRequest->serviceMessage = connectNotify;
      SendRequest(deferNotifyRequest);
    }
  },
  [this](td::td_api::authorizationStateLoggingOut&)
  {
    LOG_DEBUG("auth logging out");
    m_Authorized = false;
  },
  [](td::td_api::authorizationStateClosing&)
  {
    LOG_DEBUG("auth closing");
  },
  [this](td::td_api::authorizationStateClosed&)
  {
    LOG_DEBUG("auth closed");
    m_Authorized = false;
    m_Running = false;

    if (m_WasAuthorized)
    {
      LOG_WARNING("session closed by other device");
      StartAuthInput(AuthInputSessionClosed);
    }
  },
  [this](td::td_api::authorizationStateWaitCode&)
  {
    LOG_DEBUG("auth wait code");
    if (m_IsSetup)
    {
      LOG_DEBUG("fresh code");
    }
    else
    {
      LOG_DEBUG("reinit code");
      if (!m_IsReinit)
      {
        m_IsReinit = true;
        SetProtocolUiControl(true);
        std::cout << "Telegram reauthentication for " << GetProfilePhoneNumber() << " required\n\n";
      }
    }

    StartAuthInput(AuthInputCode);
  },
  [this](td::td_api::authorizationStateWaitRegistration&)
  {
    LOG_DEBUG("auth wait registration");
    if (m_IsSetup || m_IsReinit)
    {
      StartAuthInput(AuthInputRegistration);
    }
    else
    {
      LOG_DEBUG("Unexpected state");
      m_Running = false;
    }
  },
  [this](td::td_api::authorizationStateWaitPassword&)
  {
    LOG_DEBUG("auth wait password");
    if (m_IsSetup || m_IsReinit)
    {
      StartAuthInput(AuthInputPassword);
    }
    else
    {
      LOG_DEBUG("unexpected state");
      m_Running = false;
    }
  },
  [this](td::td_api::authorizationStateWaitPhoneNumber&)
  {
    LOG_DEBUG("auth wait phone number");
    if (!SetupUtil::GetConfigOrEnvFlag("USE_PAIRING_CODE"))
    {
      LOG_DEBUG("requesting QR auth");
      SendQuery(td::td_api::make_object<td::td_api::requestQrCodeAuthentication>(
                  std::vector<int64_t>{}),
                CreateAuthQueryHandler());
    }
    else
    {
      std::string phone_number;
      if (m_IsSetup)
      {
        LOG_DEBUG("fresh number");
        phone_number = m_SetupPhoneNumber;
      }
      else
      {
        LOG_DEBUG("reinit number");
        phone_number = GetProfilePhoneNumber();
        if (!m_IsReinit)
        {
          m_IsReinit = true;
          SetProtocolUiControl(true);
          std::cout << "Telegram reauthentication for " << phone_number << " required\n\n";
        }
      }

      SendQuery(td::td_api::make_object<td::td_api::setAuthenticationPhoneNumber>(phone_number,
                                                                                  nullptr),
                CreateAuthQueryHandler());
    }
  },
  [this](td::td_api::authorizationStateWaitTdlibParameters&)
  {
    LOG_DEBUG("auth wait tdlib parameters");
    std::string key;
    if (m_IsSetup)
    {
      // generate new key during setup
      key = GetRandomString(16);
      m_Config.Set("local_key", key);
    }
    else
    {
      // use saved local encryption key
      key = m_Config.Get("local_key");
      if (key.empty())
      {
        LOG_WARNING("local_key is not set");
      }
    }

    const std::string dbPath(m_ProfileDir + std::string("/tdlib"));
    auto set_parameters = td::td_api::make_object<td::td_api::setTdlibParameters>();
    set_parameters->use_test_dc_ = false;
    set_parameters->database_directory_ = dbPath;
    set_parameters->database_encryption_key_ = key;
    set_parameters->use_message_database_ = true;
    set_parameters->use_secret_chats_ = true;

    std::string apiId = getenv("TG_APIID") ? getenv("TG_APIID")
      : StrUtil::StrFromHex("3130343132303237");
    set_parameters->api_id_ = StrUtil::ToInteger(apiId);

    std::string apiHash = getenv("TG_APIHASH") ? getenv("TG_APIHASH")
      : StrUtil::StrFromHex("3536373261353832633265666532643939363232326636343237386563616163");
    set_parameters->api_hash_ = apiHash;

    set_parameters->system_language_code_ = "en";
    set_parameters->device_model_ = "Desktop";
#if defined(__linux__)
    set_parameters->system_version_ = "Linux";
#elif defined(__APPLE__)
    set_parameters->system_version_ = "Darwin";
#elif defined(__FreeBSD__)
    set_parameters->system_version_ = "FreeBSD";
#elif defined(__OpenBSD__)
    set_parameters->system_version_ = "OpenBSD";
#else
    set_parameters->system_version_ = "Unknown";
#endif
    static std::string appVersion = AppUtil::GetAppVersion();
    set_parameters->application_version_ = appVersion.c_str();
    SendQuery(std::move(set_parameters), CreateAuthQueryHandler());
  },
  [this](td::td_api::authorizationStateWaitOtherDeviceConfirmation& state)
  {
    LOG_DEBUG("auth wait other device link");
    if (!m_IsSetup && !m_IsReinit)
    {
      m_IsReinit = true;
      SetProtocolUiControl(true);
      std::cout << "Telegram reauthentication for " << GetProfilePhoneNumber() << " required\n\n";
    }

    // An agent signing in a PcL account approves the link from that account's own session: the
    // link goes only to the private file HARBOR_LOGIN_LINK_FILE names, rewritten whenever Telegram
    // renews it, and never to the terminal.
    if (const char* linkFile = getenv("HARBOR_LOGIN_LINK_FILE"))
    {
      const std::string temporary = std::string(linkFile) + ".partial";
      const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
      const bool written = fd >= 0 && write(fd, state.link_.data(), state.link_.size()) == (ssize_t)state.link_.size();
      if (fd >= 0) close(fd);
      if (written && rename(temporary.c_str(), linkFile) == 0)
        std::cout << "\nThe Telegram login link is in the file HARBOR_LOGIN_LINK_FILE names; approve it from the account's session.\n";
      else
        std::cout << "\nCould not write the Telegram login link to " << linkFile << ": " << strerror(errno) << "\n";
      return;
    }
    std::cout << "\nOpen Telegram on your phone, go to Settings -> Devices\n";
    std::cout << "and click Link Desktop Device and scan the QR code.\n\n";
    if (SetupUtil::HasGui())
    {
      std::string qrPath = FileUtil::GetTempDir() + "/tg_qr.png";
      if (QrUtil::WritePngFile(state.link_, qrPath))
      {
        SetupUtil::ShowImage(qrPath);
      }
    }
    else
    {
      std::cout << QrUtil::ToTerminalString(state.link_);
    }

    LOG_DEBUG("Link URL: %s", state.link_.c_str());
  },
  [this](auto& anystate)
  {
    LOG_DEBUG("auth other state %d", anystate.ID);
    m_Running = false;
  }
  ));
  // *INDENT-ON*
}

void TgChat::Impl::StartAuthInput(AuthInputType p_Type)
{
  {
    std::unique_lock<std::mutex> lock(m_AuthInputMutex);
    m_AuthInputType = p_Type;
    m_AuthInputQueryId = m_AuthQueryId;
  }

  if (!m_AuthInputThread.joinable())
  {
    m_AuthInputThread = std::thread(&TgChat::Impl::AuthInputLoop, this);
  }

  m_AuthInputCondVar.notify_one();
}

void TgChat::Impl::StopAuthInput()
{
  {
    std::unique_lock<std::mutex> lock(m_AuthInputMutex);
    m_AuthInputType = AuthInputNone;
  }
  m_AuthInputCondVar.notify_one();

  // Shared-session input has already been cancelled before profile shutdown. Join
  // its reader so it cannot touch this profile after destruction. Classic setup
  // retains its existing detached stdin behavior.
  if (m_AuthInputThread.joinable())
  {
    if (m_AuthInputCancellable) m_AuthInputThread.join();
    else m_AuthInputThread.detach();
  }
}

void TgChat::Impl::AuthInputLoop()
{
  while (true)
  {
    AuthInputType inputType = AuthInputNone;
    std::uint64_t authQueryId = 0;

    {
      std::unique_lock<std::mutex> lock(m_AuthInputMutex);
      m_AuthInputCondVar.wait(lock, [this]()
      {
        return (m_AuthInputType != AuthInputNone) || !m_Running;
      });

      if (!m_Running && (m_AuthInputType == AuthInputNone)) return;

      inputType = m_AuthInputType;
      authQueryId = m_AuthInputQueryId;
      m_AuthInputType = AuthInputNone;
    }

    switch (inputType)
    {
      case AuthInputCode:
        {
          std::cout << "Enter authentication code: ";
          std::string code;
          std::getline(std::cin, code);
          if (std::cin.fail() || std::cin.eof())
          {
            m_Running = false;
            SetProtocolUiControl(false);
            CallMessageHandler(std::make_shared<ConnectNotify>(m_ProfileId));
            return;
          }
          if (m_AuthQueryId != authQueryId) break;
          SendQuery(td::td_api::make_object<td::td_api::checkAuthenticationCode>(code),
                    CreateAuthQueryHandler());
        }
        break;

      case AuthInputPassword:
        {
          std::cout << "Enter authentication password: ";
          std::string password = StrUtil::GetPass();
          if (std::cin.fail() || std::cin.eof())
          {
            m_Running = false;
            SetProtocolUiControl(false);
            CallMessageHandler(std::make_shared<ConnectNotify>(m_ProfileId));
            return;
          }
          if (m_AuthQueryId != authQueryId) break;
          SendQuery(td::td_api::make_object<td::td_api::checkAuthenticationPassword>(password),
                    CreateAuthQueryHandler());
        }
        break;

      case AuthInputRegistration:
        {
          std::string first_name;
          std::string last_name;
          std::cout << "Enter your first name: ";
          std::getline(std::cin, first_name);
          if (std::cin.fail() || std::cin.eof())
          {
            m_Running = false;
            SetProtocolUiControl(false);
            CallMessageHandler(std::make_shared<ConnectNotify>(m_ProfileId));
            return;
          }

          std::cout << "Enter your last name: ";
          std::getline(std::cin, last_name);
          if (std::cin.fail() || std::cin.eof())
          {
            m_Running = false;
            SetProtocolUiControl(false);
            CallMessageHandler(std::make_shared<ConnectNotify>(m_ProfileId));
            return;
          }
          if (m_AuthQueryId != authQueryId) break;
          bool disable_notification = false;
          SendQuery(td::td_api::make_object<td::td_api::registerUser>(first_name, last_name, disable_notification),
                    CreateAuthQueryHandler());
        }
        break;

      case AuthInputSessionClosed:
        {
          SetProtocolUiControl(true);
          std::cout << "\n";
          std::cout << "WARNING: Session terminated by other device.\n";
          std::cout << "Please restart nchat to reauthenticate. Press ENTER to continue.\n";
          std::string str;
          std::getline(std::cin, str);
          SetProtocolUiControl(false);
          LOG_TRACE("request app exit");
          std::shared_ptr<RequestAppExitNotify> requestAppExitNotify =
            std::make_shared<RequestAppExitNotify>(m_ProfileId);
          CallMessageHandler(requestAppExitNotify);
        }
        return;

      default:
        break;
    }
  }
}

std::shared_ptr<ChatFoldersNotify> TgChat::Impl::ChatFoldersState(uint64_t p_RequestId) const
{
  auto chatFoldersNotify = std::make_shared<ChatFoldersNotify>(m_ProfileId);
  chatFoldersNotify->requestId = p_RequestId;
  for (const auto& folder : m_ChatFolders)
  {
    ChatFolder chatFolder;
    chatFolder.id = folder.first;
    chatFolder.name = folder.second;
    auto chats = m_ChatFolderChats.find(folder.first);
    if (chats != m_ChatFolderChats.end())
    {
      for (const int64_t chatId : chats->second)
      {
        chatFolder.chatIds.push_back(StrUtil::NumToHex(chatId));
      }
    }
    chatFoldersNotify->folders.push_back(chatFolder);
  }
  return chatFoldersNotify;
}

void TgChat::Impl::SetChatFolderMember(int64_t p_ChatId, int32_t p_FolderId, bool p_IsMember)
{
  auto folder = m_ChatFolderChats.find(p_FolderId);
  if (folder == m_ChatFolderChats.end()) return;

  const bool changed = p_IsMember ? folder->second.insert(p_ChatId).second : (folder->second.erase(p_ChatId) > 0);
  if (changed && !m_LoadingChatFolders.count(p_FolderId))
  {
    LOG_TRACE("chat folder %d member %lld %d", p_FolderId, (long long)p_ChatId, p_IsMember);
    CallMessageHandler(ChatFoldersState(0));
  }
}

void TgChat::Impl::SendQuery(td::td_api::object_ptr<td::td_api::Function> f,
                             std::function<void(Object)> handler)
{
  auto request_id = GetNextQueryId();
  if (handler)
  {
    std::unique_lock<std::mutex> lock(m_HandlersMutex);
    m_Handlers.emplace(request_id, std::move(handler));
  }

  if (m_ClientManager)
  {
    m_ClientManager->send(m_ClientId, request_id, std::move(f));
  }
}

void TgChat::Impl::CheckAuthError(Object object)
{
  if (object->get_id() == td::td_api::error::ID)
  {
    auto error = td::move_tl_object_as<td::td_api::error>(object);
    LOG_WARNING("auth error \"%s\"", to_string(error).c_str());
    if (m_IsSetup || m_IsReinit)
    {
      std::cout << "Authentication error: " << error->message_ << "\n";
      if (m_IsReinit)
      {
        SetProtocolUiControl(false);
      }

      m_IsSetup = false;
      m_IsReinit = false;

      LOG_TRACE("request app exit");
      std::shared_ptr<RequestAppExitNotify> requestAppExitNotify =
        std::make_shared<RequestAppExitNotify>(m_ProfileId);
      CallMessageHandler(requestAppExitNotify);
    }

    m_Running = false;
    Status::Clear(m_ProfileId, Status::FlagConnecting);
  }
}

void TgChat::Impl::CreateChat(Object p_Object)
{
  Status::Clear(m_ProfileId, Status::FlagUpdating);

  if (p_Object->get_id() == td::td_api::error::ID)
  {
    LOG_WARNING("create chat failed");
    return;
  }

  auto chat = td::move_tl_object_as<td::td_api::chat>(p_Object);
  int64_t chatId = chat->id_;

  ChatInfo chatInfo;
  chatInfo.id = StrUtil::NumToHex(chatId);

  std::shared_ptr<CreateChatNotify> createChatNotify = std::make_shared<CreateChatNotify>(m_ProfileId);
  createChatNotify->success = true;
  createChatNotify->chatInfo = chatInfo;

  CallMessageHandler(createChatNotify);

  // Ensure the chat is in the main list (unarchives if needed, no-op otherwise)
  auto add_chat_to_list = td::td_api::make_object<td::td_api::addChatToList>();
  add_chat_to_list->chat_id_ = chatId;
  add_chat_to_list->chat_list_ = td::td_api::make_object<td::td_api::chatListMain>();
  SendQuery(std::move(add_chat_to_list), [](Object) { });
}

std::string TgChat::Impl::GetRandomString(size_t p_Len)
{
  srand(time(0));
  std::string str = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  std::string newstr;
  int pos;
  while (newstr.size() != p_Len)
  {
    pos = ((rand() % (str.size() - 1)));
    newstr += str.substr(pos, 1);
  }
  return newstr;
}

std::uint64_t TgChat::Impl::GetNextQueryId()
{
  std::unique_lock<std::mutex> lock(m_CurrentQueryIdMutex);
  return ++m_CurrentQueryId;
}

std::int64_t TgChat::Impl::GetSenderId(td::td_api::object_ptr<td::td_api::MessageSender>&& p_TdMessageSender)
{
  std::int64_t senderId = 0;
  if (p_TdMessageSender)
  {
    if (p_TdMessageSender->get_id() == td::td_api::messageSenderUser::ID)
    {
      auto& message_sender_user =
        static_cast<const td::td_api::messageSenderUser&>(*p_TdMessageSender);
      senderId = message_sender_user.user_id_;
    }
    else if (p_TdMessageSender->get_id() == td::td_api::messageSenderChat::ID)
    {
      auto& message_sender_chat =
        static_cast<const td::td_api::messageSenderChat&>(*p_TdMessageSender);
      senderId = message_sender_chat.chat_id_;
    }
  }

  return senderId;
}

static int32_t BytePosToUtf16Pos(const std::string& p_Str, size_t p_BytePos)
{
  int32_t utf16Units = 0;
  size_t i = 0;
  while (i < p_Str.size() && i < p_BytePos)
  {
    unsigned char c = static_cast<unsigned char>(p_Str[i]);
    if (c < 0x80)
    {
      i += 1;
      utf16Units += 1;
    }
    else if (c < 0xE0)
    {
      i += 2;
      utf16Units += 1;
    }
    else if (c < 0xF0)
    {
      i += 3;
      utf16Units += 1;
    }
    else
    {
      i += 4;
      utf16Units += 2; // surrogate pair = 2 UTF-16 code units
    }
  }
  return utf16Units;
}

void TgChat::Impl::ProcessMentionEntities(td::td_api::object_ptr<td::td_api::formattedText>& p_FormattedText)
{
  static const bool bracketQuote = AppConfig::GetBool("mentions_quoted");
  // shared with tests/harbor/richtext_producer_test.cpp
  TelegramRichText::ExpandMentions(*p_FormattedText, bracketQuote);
}

std::string TgChat::Impl::PreprocessMentionText(const std::string& p_Text,
                                                const std::map<std::string, std::string>& p_Mentions,
                                                std::vector<MentionInfo>& p_MentionInfos)
{
  p_MentionInfos.clear();
  std::string text = p_Text;

  // Collect mention positions in forward pass
  struct MentionPos
  {
    size_t patternStart; // byte offset of '@'
    size_t patternEnd;   // byte offset past the full pattern
    std::string displayName;
    std::string userId;
  };
  std::vector<MentionPos> positions;

  size_t pos = 0;
  while (pos < text.size())
  {
    size_t atPos = text.find('@', pos);
    if (atPos == std::string::npos) break;

    std::string name;
    size_t fullEnd = 0;

    if (atPos + 1 < text.size() && text[atPos + 1] == '[')
    {
      // @[Name With Spaces] pattern
      size_t closeBracket = text.find(']', atPos + 2);
      if (closeBracket != std::string::npos)
      {
        name = text.substr(atPos + 2, closeBracket - (atPos + 2));
        fullEnd = closeBracket + 1;
      }
    }

    if (name.empty() && atPos + 1 < text.size())
    {
      // @Name pattern (word chars until space/end)
      size_t namePos = atPos + 1;
      size_t end = namePos;
      while (end < text.size() && text[end] != ' ' && text[end] != '\n' &&
             text[end] != '\t' && text[end] != '@')
      {
        end++;
      }
      if (end > namePos)
      {
        name = text.substr(namePos, end - namePos);
        fullEnd = end;
      }
    }

    if (!name.empty())
    {
      auto it = p_Mentions.find(name);
      if (it == p_Mentions.end())
      {
        // Trim trailing punctuation and retry
        std::string trimmed = name;
        while (!trimmed.empty() && (trimmed.back() == '.' || trimmed.back() == ',' ||
                                    trimmed.back() == '!' || trimmed.back() == '?' ||
                                    trimmed.back() == ':' || trimmed.back() == ';'))
        {
          trimmed.pop_back();
        }
        if (trimmed != name)
        {
          it = p_Mentions.find(trimmed);
          if (it != p_Mentions.end())
          {
            // Adjust fullEnd to exclude trimmed punctuation
            fullEnd -= (name.size() - trimmed.size());
            name = trimmed;
          }
        }
      }
      if (it != p_Mentions.end())
      {
        // The whole name is the mention's visible text: a mention-name
        // entity may span spaces, so @[Amelia Tan] arrives as "Amelia Tan"
        MentionPos mp;
        mp.patternStart = atPos;
        mp.patternEnd = fullEnd;
        mp.displayName = name;
        mp.userId = it->second;
        positions.push_back(mp);
        pos = fullEnd;
        continue;
      }
    }

    pos = atPos + 1;
  }

  // Replace in reverse order to keep earlier byte offsets valid
  for (int i = static_cast<int>(positions.size()) - 1; i >= 0; --i)
  {
    const MentionPos& mp = positions[i];
    text.replace(mp.patternStart, mp.patternEnd - mp.patternStart, mp.displayName);
  }

  // Build MentionInfo with final byte positions
  // Since we replaced in reverse, positions[0..n] patternStart values are still valid
  for (const auto& mp : positions)
  {
    MentionInfo info;
    info.bytePos = mp.patternStart;
    info.displayName = mp.displayName;
    info.userId = mp.userId;
    p_MentionInfos.push_back(info);
  }

  return text;
}

void TgChat::Impl::AddMentionEntities(td::td_api::object_ptr<td::td_api::formattedText>& p_FormattedText,
                                      const std::vector<MentionInfo>& p_MentionInfos)
{
  if (!p_FormattedText || p_MentionInfos.empty()) return;

  const std::string& text = p_FormattedText->text_;
  auto& entities = p_FormattedText->entities_;

  for (const auto& info : p_MentionInfos)
  {
    // Find the displayName in the formatted text at or near the expected position
    size_t foundPos = text.find(info.displayName, info.bytePos);
    if (foundPos == std::string::npos)
    {
      foundPos = text.find(info.displayName);
    }
    if (foundPos == std::string::npos)
    {
      LOG_WARNING("Could not find mention displayName '%s' in formatted text", info.displayName.c_str());
      continue;
    }

    int32_t utf16Offset = BytePosToUtf16Pos(text, foundPos);
    int32_t utf16Len = BytePosToUtf16Pos(info.displayName, info.displayName.size());

    int64_t userId = StrUtil::NumFromHex<int64_t>(info.userId);
    auto mentionType = td::td_api::make_object<td::td_api::textEntityTypeMentionName>(userId);
    auto mentionEntity = td::td_api::make_object<td::td_api::textEntity>(
      utf16Offset, utf16Len, std::move(mentionType));
    entities.push_back(std::move(mentionEntity));
  }
}

std::string TgChat::Impl::GetText(td::td_api::object_ptr<td::td_api::formattedText>&& p_FormattedText,
                                  std::string* p_RichText)
{
  if (!p_FormattedText) return "";

  ProcessMentionEntities(p_FormattedText);
  if (p_RichText)
  {
    // native text and ranges, before getMarkdownText serializes some and drops the rest
    *p_RichText = TelegramRichText::Encode(*p_FormattedText);
  }

  std::string text = p_FormattedText->text_;
  static const bool markdownEnabled = (m_Config.Get("markdown_enabled") == "1");
  static const int32_t markdownVersion = (m_Config.Get("markdown_version") == "1") ? 1 : 2;
  if (markdownEnabled)
  {
    auto getMarkdownText = td::td_api::make_object<td::td_api::getMarkdownText>(std::move(p_FormattedText));
    td::Client::Request parseRequest{ 2, std::move(getMarkdownText) };
    auto parseResponse = td::Client::execute(std::move(parseRequest));
    if (parseResponse.object->get_id() == td::td_api::formattedText::ID)
    {
      auto formattedText = td::td_api::move_object_as<td::td_api::formattedText>(parseResponse.object);
      text = formattedText->text_;
      if (markdownVersion == 1)
      {
        text = ConvertMarkdownV2ToV1(text);
      }
    }
  }

  return text;
}

static std::string TrimVcardStr(const std::string& p_Str)
{
  static const std::string whitespace = " \t\r\n";
  const size_t begin = p_Str.find_first_not_of(whitespace);
  if (begin == std::string::npos) return std::string();

  const size_t end = p_Str.find_last_not_of(whitespace);
  return p_Str.substr(begin, end - begin + 1);
}

// Get values of a vCard field (ex: "TEL", "EMAIL"), ignoring any item group prefix and type params,
// i.e. "item1.EMAIL;type=INTERNET:a@b.c" is treated as field "EMAIL" with value "a@b.c".
static std::vector<std::string> GetVcardValues(const std::string& p_Vcard, const std::string& p_Field)
{
  std::vector<std::string> values;
  const std::vector<std::string> lines = StrUtil::Split(p_Vcard, '\n');
  for (const auto& line : lines)
  {
    const size_t colonPos = line.find(':');
    if (colonPos == std::string::npos) continue;

    std::string field = line.substr(0, colonPos);
    const size_t semiPos = field.find(';');
    if (semiPos != std::string::npos)
    {
      field = field.substr(0, semiPos);
    }

    const size_t dotPos = field.find('.');
    if (dotPos != std::string::npos)
    {
      field = field.substr(dotPos + 1);
    }

    if (StrUtil::ToLower(TrimVcardStr(field)) != StrUtil::ToLower(p_Field)) continue;

    const std::string value = TrimVcardStr(line.substr(colonPos + 1));
    if (value.empty()) continue;

    values.push_back(value);
  }

  return values;
}

// A message kind Harbor has no words for reads as TDLib's own name for it, in plain words: "messageForumTopicEdited"
// reads "Forum topic edited". TDLib's to_string starts with the type's name.
static std::string UnwordedMessageText(const td::td_api::MessageContent& p_TdMessageContent)
{
  const std::string dump = td::td_api::to_string(p_TdMessageContent);
  std::string name = dump.substr(0, dump.find_first_of(" {\n"));
  if (name.rfind("message", 0) == 0) name = name.substr(7);
  std::string text;
  for (const char c : name)
  {
    if (std::isupper(static_cast<unsigned char>(c)))
    {
      if (!text.empty()) text += ' ';
      text += text.empty() ? c : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    else
    {
      text += text.empty() ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
    }
  }
  return text.empty() ? "Message" : text;
}

// Format a contact card as "[Contact]" tag on its own line, followed by "Field: value" lines.
static std::string GetContactText(const td::td_api::contact& p_Contact)
{
  std::vector<std::string> lines;

  std::string name = p_Contact.first_name_;
  if (!p_Contact.last_name_.empty())
  {
    if (!name.empty())
    {
      name += " ";
    }

    name += p_Contact.last_name_;
  }

  name = TrimVcardStr(name);
  if (!name.empty())
  {
    lines.push_back("Name: " + name);
  }

  const std::string phone = TrimVcardStr(p_Contact.phone_number_);
  if (!phone.empty())
  {
    lines.push_back("Phone: " + phone);
  }

  const std::vector<std::string> emails = GetVcardValues(p_Contact.vcard_, "EMAIL");
  if (!emails.empty())
  {
    lines.push_back("Email: " + StrUtil::Join(emails, ", "));
  }

  if (lines.empty()) return "[Contact]";

  return "[Contact]\n" + StrUtil::Join(lines, "\n");
}

void TgChat::Impl::TdMessageContentConvert(td::td_api::MessageContent& p_TdMessageContent, int64_t p_SenderId,
                                           std::string& p_Text, std::string& p_FileInfo,
                                           std::string* p_RichText)
{
  if (p_TdMessageContent.get_id() == td::td_api::messageText::ID)
  {
    auto& messageText = static_cast<td::td_api::messageText&>(p_TdMessageContent);
    p_Text = GetText(std::move(messageText.text_), p_RichText);
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageAnimatedEmoji::ID)
  {
    auto& messageAnimatedEmoji = static_cast<td::td_api::messageAnimatedEmoji&>(p_TdMessageContent);
    p_Text = messageAnimatedEmoji.emoji_;
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageAnimation::ID)
  {
    auto& messageAnimation = static_cast<td::td_api::messageAnimation&>(p_TdMessageContent);
    auto& animation = messageAnimation.animation_;
    p_Text = GetText(std::move(messageAnimation.caption_), p_RichText);

    auto& animationFile = animation->animation_;
    auto& localFile = animationFile->local_;
    auto& localPath = localFile->path_;
    FileInfo fileInfo;
    std::string id = animationFile->remote_->id_;
    fileInfo.fileId = id;
    if (!localPath.empty())
    {
      fileInfo.filePath = localPath;
      fileInfo.fileStatus = FileStatusDownloaded;
    }
    else
    {
      fileInfo.filePath = "[Animation]";
      fileInfo.fileStatus = FileStatusNotDownloaded;
    }

    p_FileInfo = ProtocolUtil::FileInfoToHex(fileInfo);
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageAudio::ID)
  {
    auto& messageAudio = static_cast<td::td_api::messageAudio&>(p_TdMessageContent);

    std::string id = messageAudio.audio_->audio_->remote_->id_;
    std::string path = messageAudio.audio_->audio_->local_->path_;
    std::string fileName = messageAudio.audio_->file_name_;
    p_Text = GetText(std::move(messageAudio.caption_), p_RichText);
    FileInfo fileInfo;
    fileInfo.fileId = id;
    if (!path.empty())
    {
      fileInfo.filePath = path;
      fileInfo.fileStatus = FileStatusDownloaded;
    }
    else
    {
      fileInfo.filePath = fileName;
      fileInfo.fileStatus = FileStatusNotDownloaded;
    }

    p_FileInfo = ProtocolUtil::FileInfoToHex(fileInfo);
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageCall::ID)
  {
    p_Text = "[Call]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageContact::ID)
  {
    auto& messageContact = static_cast<td::td_api::messageContact&>(p_TdMessageContent);
    p_Text = GetContactText(*messageContact.contact_);
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageLocation::ID)
  {
    p_Text = "[Location]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageLiveLocation::ID)
  {
    p_Text = "[LiveLocation]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageContactRegistered::ID)
  {
    p_Text = "[Joined Telegram]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageCustomServiceAction::ID)
  {
    p_Text = "[CustomServiceAction]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageDocument::ID)
  {
    auto& messageDocument = static_cast<td::td_api::messageDocument&>(p_TdMessageContent);

    std::string id = messageDocument.document_->document_->remote_->id_;
    std::string path = messageDocument.document_->document_->local_->path_;
    std::string fileName = messageDocument.document_->file_name_;
    p_Text = GetText(std::move(messageDocument.caption_), p_RichText);
    FileInfo fileInfo;
    fileInfo.fileId = id;
    if (!path.empty())
    {
      fileInfo.filePath = path;
      fileInfo.fileStatus = FileStatusDownloaded;
    }
    else
    {
      fileInfo.filePath = fileName;
      fileInfo.fileStatus = FileStatusNotDownloaded;
    }

    p_FileInfo = ProtocolUtil::FileInfoToHex(fileInfo);
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messagePhoto::ID)
  {
    auto& messagePhoto = static_cast<td::td_api::messagePhoto&>(p_TdMessageContent);
    auto& photo = messagePhoto.photo_;
    auto& sizes = photo->sizes_;
    p_Text = GetText(std::move(messagePhoto.caption_), p_RichText);
    if (!sizes.empty())
    {
      const FileInfo fileInfo = TelegramPhoto::File(*photo);

      p_FileInfo = ProtocolUtil::FileInfoToHex(fileInfo);
    }
    else
    {
      p_Text = "[Photo Error]";
    }
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageSticker::ID)
  {
    auto& messageSticker = static_cast<td::td_api::messageSticker&>(p_TdMessageContent);
    auto& sticker = messageSticker.sticker_;
    p_Text = sticker->emoji_;

    auto& stickerFile = sticker->sticker_;
    auto& localFile = stickerFile->local_;
    auto& localPath = localFile->path_;
    FileInfo fileInfo;
    std::string id = stickerFile->remote_->id_;
    fileInfo.fileId = id;
    if (!localPath.empty())
    {
      fileInfo.filePath = localPath;
      fileInfo.fileStatus = FileStatusDownloaded;
    }
    else
    {
      fileInfo.filePath = "[Sticker]";
      fileInfo.fileStatus = FileStatusNotDownloaded;
    }

    p_FileInfo = ProtocolUtil::FileInfoToHex(fileInfo);
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageVideo::ID)
  {
    auto& messageVideo = static_cast<td::td_api::messageVideo&>(p_TdMessageContent);
    p_Text = GetText(std::move(messageVideo.caption_), p_RichText);
    auto& video = messageVideo.video_;
    auto& videoFile = video->video_;

    auto& localFile = videoFile->local_;
    auto& localPath = localFile->path_;
    FileInfo fileInfo;
    std::string id = videoFile->remote_->id_;
    fileInfo.fileId = id;
    if (!localPath.empty())
    {
      fileInfo.filePath = localPath;
      fileInfo.fileStatus = FileStatusDownloaded;
    }
    else
    {
      fileInfo.filePath = "[Video]";
      fileInfo.fileStatus = FileStatusNotDownloaded;
    }

    p_FileInfo = ProtocolUtil::FileInfoToHex(fileInfo);
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageVideoNote::ID)
  {
    auto& messageVideoNote = static_cast<td::td_api::messageVideoNote&>(p_TdMessageContent);
    auto& videoNote = messageVideoNote.video_note_;
    auto& videoFile = videoNote->video_;

    auto& localFile = videoFile->local_;
    auto& localPath = localFile->path_;
    FileInfo fileInfo;
    std::string id = videoFile->remote_->id_;
    fileInfo.fileId = id;
    if (!localPath.empty())
    {
      fileInfo.filePath = localPath;
      fileInfo.fileStatus = FileStatusDownloaded;
    }
    else
    {
      fileInfo.filePath = "[VideoNote]";
      fileInfo.fileStatus = FileStatusNotDownloaded;
    }

    p_FileInfo = ProtocolUtil::FileInfoToHex(fileInfo);
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageVoiceNote::ID)
  {
    auto& messageVoiceNote = static_cast<td::td_api::messageVoiceNote&>(p_TdMessageContent);

    std::string id = messageVoiceNote.voice_note_->voice_->remote_->id_;
    std::string path = messageVoiceNote.voice_note_->voice_->local_->path_;
    p_Text = GetText(std::move(messageVoiceNote.caption_), p_RichText);
    FileInfo fileInfo;
    fileInfo.fileId = id;
    if (!path.empty())
    {
      fileInfo.filePath = path;
      fileInfo.fileStatus = FileStatusDownloaded;
    }
    else
    {
      fileInfo.filePath = "[VoiceNote]";
      fileInfo.fileStatus = FileStatusNotDownloaded;
    }

    p_FileInfo = ProtocolUtil::FileInfoToHex(fileInfo);
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageChatJoinByLink::ID)
  {
    p_Text = "[Joined]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageChatAddMembers::ID)
  {
    auto& messageChatAddMembers = static_cast<td::td_api::messageChatAddMembers&>(p_TdMessageContent);
    auto ids = messageChatAddMembers.member_user_ids_;

    if ((ids.size() == 1) && (ids.at(0) == p_SenderId))
    {
      p_Text = "[Joined]";
    }
    else
    {
      std::string idsStr;
      for (auto& id : ids)
      {
        idsStr += (idsStr.empty() ? "" : ",") + GetContactName(id);
      }

      p_Text = "[Added " + idsStr + "]";
    }
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageChatDeleteMember::ID)
  {
    auto& messageChatDeleteMember = static_cast<td::td_api::messageChatDeleteMember&>(p_TdMessageContent);
    auto id = messageChatDeleteMember.user_id_;
    if (id == p_SenderId)
    {
      p_Text = "[Left]";
    }
    else
    {
      p_Text = "[Removed " + GetContactName(id) + "]";
    }
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageChatChangeTitle::ID)
  {
    auto& messageChatChangeTitle = static_cast<td::td_api::messageChatChangeTitle&>(p_TdMessageContent);
    auto title = messageChatChangeTitle.title_;
    p_Text = "[Changed group name to " + title + "]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageChatUpgradeFrom::ID)
  {
    p_Text = "[Created]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageBasicGroupChatCreate::ID)
  {
    p_Text = "[Created]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageChatSetTheme::ID)
  {
    p_Text = "[ChatSetTheme]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messagePinMessage::ID)
  {
    p_Text = "[PinMessage]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageChatSetMessageAutoDeleteTime::ID)
  {
    p_Text = "[ChatSetMessageAutoDeleteTime]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageExpiredPhoto::ID)
  {
    p_Text = "[Expired photo]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageExpiredVideo::ID)
  {
    p_Text = "[Expired video]";
  }
  else if (p_TdMessageContent.get_id() == td::td_api::messageUnsupported::ID)
  {
    p_Text = "[UnsupportedByCurrentTdlibVersion]";
  }
  else
  {
    p_Text = UnwordedMessageText(p_TdMessageContent);
  }
}

void TgChat::Impl::TdMessageConvert(td::td_api::message& p_TdMessage, ChatMessage& p_ChatMessage)
{
  if (!p_TdMessage.content_) return;

  const int64_t senderId = GetSenderId(td::move_tl_object_as<td::td_api::MessageSender>(p_TdMessage.sender_id_));
  TdMessageContentConvert(*p_TdMessage.content_, senderId, p_ChatMessage.text, p_ChatMessage.fileInfo,
                          &p_ChatMessage.richText);

  p_ChatMessage.id = StrUtil::NumToHex(p_TdMessage.id_);
  p_ChatMessage.senderId = StrUtil::NumToHex(senderId);
  p_ChatMessage.isOutgoing = p_TdMessage.is_outgoing_;
  p_ChatMessage.timeSent = (((int64_t)p_TdMessage.date_) * 1000) + (std::hash<std::string>{ }(p_ChatMessage.id) % 256);
  p_ChatMessage.isEdited = (p_TdMessage.edit_date_ > 0);
  p_ChatMessage.isPinned = p_TdMessage.is_pinned_;

  if (p_TdMessage.reply_to_ && (p_TdMessage.reply_to_->get_id() == td::td_api::messageReplyToMessage::ID))
  {
    auto& reply_to_message = static_cast<td::td_api::messageReplyToMessage&>(*p_TdMessage.reply_to_);
    TelegramReply::Convert(reply_to_message, p_ChatMessage);
    // Telegram may supply media context even if the original is inaccessible.
    if (p_ChatMessage.quotedText.empty() && reply_to_message.content_)
    {
      std::string fileInfo;
      TdMessageContentConvert(*reply_to_message.content_, 0, p_ChatMessage.quotedText, fileInfo,
                              &p_ChatMessage.quotedRichText);
      if (p_ChatMessage.quotedText.empty() && !fileInfo.empty())
        p_ChatMessage.quotedText = "Attachment";
    }
  }

  p_ChatMessage.hasMention = p_TdMessage.contains_unread_mention_;

  if (p_TdMessage.reply_markup_ && p_TdMessage.reply_markup_->get_id() == td::td_api::replyMarkupInlineKeyboard::ID)
  {
    auto& markup = static_cast<td::td_api::replyMarkupInlineKeyboard&>(*p_TdMessage.reply_markup_);
    for (auto& tdRow : markup.rows_)
    {
      std::vector<InlineButton> row;
      for (auto& tdButton : tdRow)
      {
        if (!tdButton) continue;
        InlineButton button;
        button.text = tdButton->text_;
        auto* type = tdButton->type_.get();
        switch (type ? type->get_id() : 0)
        {
          case td::td_api::inlineKeyboardButtonTypeCallback::ID:
            button.kind = InlineButtonCallback;
            button.data = static_cast<td::td_api::inlineKeyboardButtonTypeCallback*>(type)->data_;
            break;
          case td::td_api::inlineKeyboardButtonTypeUrl::ID:
            button.kind = InlineButtonUrl;
            button.data = static_cast<td::td_api::inlineKeyboardButtonTypeUrl*>(type)->url_;
            break;
          case td::td_api::inlineKeyboardButtonTypeLoginUrl::ID:
            button.kind = InlineButtonLoginUrl;
            button.data = static_cast<td::td_api::inlineKeyboardButtonTypeLoginUrl*>(type)->url_;
            break;
          case td::td_api::inlineKeyboardButtonTypeWebApp::ID:
            button.kind = InlineButtonWebApp;
            button.data = static_cast<td::td_api::inlineKeyboardButtonTypeWebApp*>(type)->url_;
            break;
          case td::td_api::inlineKeyboardButtonTypeCallbackWithPassword::ID:
            button.kind = InlineButtonCallbackWithPassword;
            break;
          case td::td_api::inlineKeyboardButtonTypeCallbackGame::ID: button.kind = InlineButtonCallbackGame; break;
          case td::td_api::inlineKeyboardButtonTypeSwitchInline::ID:
            button.kind = InlineButtonSwitchInline;
            button.data = static_cast<td::td_api::inlineKeyboardButtonTypeSwitchInline*>(type)->query_;
            break;
          case td::td_api::inlineKeyboardButtonTypeBuy::ID: button.kind = InlineButtonBuy; break;
          case td::td_api::inlineKeyboardButtonTypeUser::ID: button.kind = InlineButtonUser; break;
          case td::td_api::inlineKeyboardButtonTypeCopyText::ID:
            button.kind = InlineButtonCopyText;
            button.data = static_cast<td::td_api::inlineKeyboardButtonTypeCopyText*>(type)->text_;
            break;
          case td::td_api::inlineKeyboardButtonTypeDisabled::ID: button.kind = InlineButtonDisabled; break;
          default: button.kind = InlineButtonOther; break;
        }
        row.push_back(button);
      }
      if (!row.empty())
        p_ChatMessage.inlineKeyboard.push_back(row);
    }
  }

  if (IsSelf(p_TdMessage.chat_id_))
  {
    p_ChatMessage.isRead = true;
  }
  else if (p_TdMessage.is_outgoing_)
  {
    p_ChatMessage.isRead = (p_TdMessage.id_ <= m_LastReadOutboxMessage[p_TdMessage.chat_id_]);
    if (!p_ChatMessage.isRead)
    {
      m_UnreadOutboxMessages[p_TdMessage.chat_id_].insert(p_TdMessage.id_);
    }
  }
  else
  {
    if (m_LastReadInboxMessage.count(p_TdMessage.chat_id_) > 0)
    {
      p_ChatMessage.isRead = (p_TdMessage.id_ <= m_LastReadInboxMessage[p_TdMessage.chat_id_]);
    }
    else
    {
      p_ChatMessage.isRead = !p_TdMessage.contains_unread_mention_;
    }

    if (!p_ChatMessage.isRead)
    {
      m_UnreadInboxMessages[p_TdMessage.chat_id_].insert(p_TdMessage.id_);
    }
  }

  if (p_TdMessage.interaction_info_)
  {
    GetMsgReactions(p_TdMessage.interaction_info_, p_ChatMessage.reactions);
  }
}

void TgChat::Impl::DownloadFile(std::string p_ChatId, std::string p_MsgId, std::string p_FileId,
                                std::string p_DownloadId,
                                DownloadFileAction p_DownloadFileAction, uint64_t p_RequestId)
{
  LOG_DEBUG("download file %s %s", p_FileId.c_str(), p_DownloadId.c_str());
  try
  {
    auto download_file = td::td_api::make_object<td::td_api::downloadFile>();
    download_file->file_id_ = StrUtil::NumFromHex<std::int32_t>(p_DownloadId);
    download_file->priority_ = 32;
    download_file->synchronous_ = true;
    SendQuery(std::move(download_file),
              [this, p_ChatId, p_MsgId, p_FileId, p_DownloadFileAction, p_RequestId](Object object)
    {
      if (object->get_id() != td::td_api::file::ID)
      {
        ReportFileDownload(p_ChatId, p_MsgId, p_FileId, p_DownloadFileAction, p_RequestId);
        return;
      }
      auto file = td::move_tl_object_as<td::td_api::file>(object);
      const auto path = file->local_ && file->local_->is_downloading_completed_ ? file->local_->path_ : std::string();
      ReportFileDownload(p_ChatId, p_MsgId, p_FileId, p_DownloadFileAction, p_RequestId, path);
    });
  }
  catch (...)
  {
    ReportFileDownload(p_ChatId, p_MsgId, p_FileId, p_DownloadFileAction, p_RequestId);
  }
}

void TgChat::Impl::ReportFileDownload(const std::string& p_ChatId, const std::string& p_MsgId,
                                     const std::string& p_FileId, DownloadFileAction p_Action,
                                     uint64_t p_RequestId, const std::string& p_Path)
{
  FileInfo fileInfo;
  fileInfo.fileStatus = p_Path.empty() ? FileStatusDownloadFailed : FileStatusDownloaded;
  fileInfo.filePath = p_Path;
  fileInfo.fileId = p_FileId;

  auto notify = std::make_shared<NewMessageFileNotify>(m_ProfileId);
  notify->chatId = p_ChatId;
  notify->msgId = p_MsgId;
  notify->fileInfo = ProtocolUtil::FileInfoToHex(fileInfo);
  notify->downloadFileAction = p_Action;
  notify->requestId = p_RequestId;
  CallMessageHandler(notify);
}

uint64_t TgChat::Impl::TakePendingSend(int64_t p_ChatId, int64_t p_PendingMsgId)
{
  std::lock_guard<std::mutex> lock(m_PendingSendsMutex);
  auto it = m_PendingSends.find(std::make_pair(p_ChatId, p_PendingMsgId));
  if (it == m_PendingSends.end()) return 0;
  const uint64_t requestId = it->second;
  m_PendingSends.erase(it);
  return requestId;
}

void TgChat::Impl::RequestSponsoredMessagesIfNeeded()
{
  if (m_ChatTypes[m_CurrentChat] != ChatSuperGroupChannel) return;

#ifdef SIMULATED_SPONSORED_MESSAGES
  const int64_t intervalTime = 10 * 1000; // 10 sec
#else
  const int64_t intervalTime = 5 * 60 * 1000; // 5 min
#endif
  static std::map<int64_t, int64_t> lastTime;
  const int64_t nowTime = TimeUtil::GetCurrentTimeMSec();

  if ((nowTime - lastTime[m_CurrentChat]) >= intervalTime)
  {
    lastTime[m_CurrentChat] = nowTime;
    std::shared_ptr<DeferGetSponsoredMessagesRequest> deferGetSponsoredMessagesRequest =
      std::make_shared<DeferGetSponsoredMessagesRequest>();
    deferGetSponsoredMessagesRequest->chatId = StrUtil::NumToHex(m_CurrentChat);
    SendRequest(deferGetSponsoredMessagesRequest);
  }
}

void TgChat::Impl::GetSponsoredMessages(const std::string& p_ChatId)
{
  LOG_DEBUG("get sponsored messages %s", p_ChatId.c_str());

  // delete previous sponsored message(s) for this chat
  for (auto it =
         m_SponsoredMessageIds[p_ChatId].begin(); it != m_SponsoredMessageIds[p_ChatId].end();
       /* incremented in loop */)
  {
    const std::string msgId = *it;
    std::shared_ptr<DeleteMessageNotify> deleteMessageNotify = std::make_shared<DeleteMessageNotify>(m_ProfileId);
    deleteMessageNotify->success = true;
    deleteMessageNotify->chatId = p_ChatId;
    deleteMessageNotify->msgId = msgId;
    CallMessageHandler(deleteMessageNotify);
    it = m_SponsoredMessageIds[p_ChatId].erase(it);
  }

#ifdef SIMULATED_SPONSORED_MESSAGES
  // fake/simulated sponsored messages for dev/testing
  static int64_t sponsoredMessageId = 0;
  std::vector<ChatMessage> chatMessages;
  int num = 1 + (rand() % 2);
  for (int i = 0; i < num; ++i)
  {
    ++sponsoredMessageId;

    ChatMessage chatMessage;
    chatMessage.id = StrUtil::NumAddPrefix(StrUtil::NumToHex(sponsoredMessageId), m_SponsoredMessageMsgIdPrefix);
    chatMessage.timeSent = std::numeric_limits<int64_t>::max();
    chatMessage.isOutgoing = false;
    if ((sponsoredMessageId % 3) == 0)
    {
      chatMessage.text = "This is a long sponsored message. In fact, it has the maximum length "
        "allowed on the platform – 160 characters\xF0\x9F\x98\xAC\xF0\x9F\x98\xAC. It's "
        "promoting a bot with a start parameter."
        "\n[https://t.me/QuizBot?start=GreatMinds]";
      chatMessage.senderId = "393833303030323332";
    }
    else if ((sponsoredMessageId % 3) == 1)
    {
      chatMessage.text = "This is a regular sponsored message, it is promoting a channel."
        "\n[https://t.me/c/1001997501]";
      chatMessage.senderId = "2D31303031303031393937353031";
    }
    else if ((sponsoredMessageId % 3) == 2)
    {
      chatMessage.text = "This sponsored message is promoting a particular post in a channel."
        "\n[https://t.me/c/1006503122/172]";
      chatMessage.senderId = "2D31303031303036353033313232";
    }

    chatMessage.link = chatMessage.senderId;
    chatMessages.push_back(chatMessage);
    m_SponsoredMessageIds[p_ChatId].insert(chatMessage.id);
    LOG_DEBUG("new sponsored message %s (%d)", chatMessage.id.c_str(), sponsoredMessageId);

    // request chat type for senders
    const std::vector<std::string> chatIds = { chatMessage.senderId };
    std::shared_ptr<DeferGetChatDetailsRequest> deferGetChatDetailsRequest =
      std::make_shared<DeferGetChatDetailsRequest>();
    deferGetChatDetailsRequest->isGetTypeOnly = true;
    deferGetChatDetailsRequest->chatIds = chatIds;
    SendRequest(deferGetChatDetailsRequest);
  }

  std::shared_ptr<NewMessagesNotify> newMessagesNotify = std::make_shared<NewMessagesNotify>(m_ProfileId);
  newMessagesNotify->success = true;
  newMessagesNotify->chatId = p_ChatId;
  newMessagesNotify->chatMessages = chatMessages;
  newMessagesNotify->fromMsgId = "";
  newMessagesNotify->cached = true; // do not cache sponsored messages
  newMessagesNotify->sequence = false;
  CallMessageHandler(newMessagesNotify);
#else
  // sponsored messages from telegram
  const int64_t chatId = ChatNumber(p_ChatId);
  SendQuery(td::td_api::make_object<td::td_api::getChatSponsoredMessages>(chatId),
            [this, p_ChatId, chatId](Object object)
  {
    if (object->get_id() == td::td_api::error::ID) return;

    auto sponsoredMessages = td::move_tl_object_as<td::td_api::sponsoredMessages>(object);

    std::vector<ChatMessage> chatMessages;
    for (auto it = sponsoredMessages->messages_.begin(); it != sponsoredMessages->messages_.end(); ++it)
    {
      auto sponsoredMessage = td::move_tl_object_as<td::td_api::sponsoredMessage>(*it);

      const int64_t sponsoredMessageId = sponsoredMessage->message_id_;

      ChatMessage chatMessage;
      TdMessageContentConvert(*sponsoredMessage->content_, chatId, chatMessage.text, chatMessage.fileInfo);

      chatMessage.id = StrUtil::NumAddPrefix(StrUtil::NumToHex(sponsoredMessageId), m_SponsoredMessageMsgIdPrefix);
      chatMessage.timeSent = std::numeric_limits<int64_t>::max();
      chatMessage.isOutgoing = false;

      const std::string contactName = sponsoredMessage->title_;
      const int64_t contactId = GetDummyUserId(contactName);
      chatMessage.senderId = StrUtil::NumToHex(contactId);

      td::td_api::object_ptr<td::td_api::InternalLinkType> link;
      std::string url = sponsoredMessage->sponsor_->url_;
      if (!url.empty())
      {
        chatMessage.text += "\n" + url + "";
      }

      chatMessages.push_back(chatMessage);
      m_SponsoredMessageIds[p_ChatId].insert(chatMessage.id);
      LOG_DEBUG("new sponsored message %s (%lld)", chatMessage.id.c_str(), sponsoredMessageId);

      // provide info for sender
      ContactInfo contactInfo;
      contactInfo.id = StrUtil::NumToHex(contactId);
      contactInfo.name = contactName;
      contactInfo.isSelf = IsSelf(contactId);
      m_ContactInfos[contactId] = contactInfo;

      std::vector<ContactInfo> contactInfos;
      contactInfos.push_back(contactInfo);

      std::shared_ptr<NewContactsNotify> newContactsNotify =
        std::make_shared<NewContactsNotify>(m_ProfileId);
      newContactsNotify->contactInfos = contactInfos;
      CallMessageHandler(newContactsNotify);
    }

    std::shared_ptr<NewMessagesNotify> newMessagesNotify = std::make_shared<NewMessagesNotify>(m_ProfileId);
    newMessagesNotify->success = true;
    newMessagesNotify->chatId = p_ChatId;
    newMessagesNotify->chatMessages = chatMessages;
    newMessagesNotify->fromMsgId = "";
    newMessagesNotify->cached = true; // do not cache sponsored messages
    newMessagesNotify->sequence = false;
    CallMessageHandler(newMessagesNotify);
  });
#endif
}

void TgChat::Impl::ViewSponsoredMessage(const std::string& p_ChatId, const std::string& p_MsgId)
{
  if (!m_SponsoredMessageIds[p_ChatId].count(p_MsgId)) return;

  const int64_t msgId = StrUtil::NumFromHex<std::int64_t>(p_MsgId);
  LOG_DEBUG("view sponsored message %s (%lld)", p_MsgId.c_str(), msgId);

#ifdef SIMULATED_SPONSORED_MESSAGES
  // fake/simulated sponsored messages for dev/testing
#else
  // sponsored messages from telegram
  const int64_t chatId = ChatNumber(p_ChatId);
  const std::vector<std::int64_t> msgIds = { msgId };
  auto view_messages = td::td_api::make_object<td::td_api::viewMessages>();
  view_messages->chat_id_ = chatId;
  view_messages->message_ids_ = msgIds;
  view_messages->force_read_ = true;
  view_messages->source_ = td::td_api::make_object<td::td_api::messageSourceChatHistory>();

  SendQuery(std::move(view_messages), [msgId](Object object)
  {
    if (object->get_id() == td::td_api::error::ID)
    {
      auto error = td::td_api::move_object_as<td::td_api::error>(object);
      LOG_WARNING("view sponsored message failed %lld code %d (%s)", msgId, error->code_, error->message_.c_str());
    }
    else
    {
      LOG_TRACE("view sponsored message ok %lld", msgId);
    }
  });
#endif
}

bool TgChat::Impl::IsSponsoredMessageId(const std::string& p_MsgId)
{
  return StrUtil::NumHasPrefix(p_MsgId, m_SponsoredMessageMsgIdPrefix);
}

bool TgChat::Impl::IsGroup(int64_t p_UserId)
{
  return (p_UserId < 0);
}

bool TgChat::Impl::IsSelf(int64_t p_UserId)
{
  return (p_UserId == m_SelfUserId);
}

std::string TgChat::Impl::GetContactName(int64_t p_UserId)
{
  auto it = m_ContactInfos.find(p_UserId);
  if (it != m_ContactInfos.end())
  {
    return it->second.name;
  }
  else
  {
    return std::to_string(p_UserId);
  }
}

std::string TgChat::Impl::MessageChatId(const td::td_api::message& message)
{
  const auto parent = StrUtil::NumToHex(message.chat_id_);
  if (m_IncludeForumTopics && message.topic_id_ && message.topic_id_->get_id() == td::td_api::messageTopicForum::ID) {
    auto id = ConversationId(message.chat_id_, static_cast<const td::td_api::messageTopicForum&>(*message.topic_id_).forum_topic_id_);
    m_MessageTopics[{parent, StrUtil::NumToHex(message.id_)}] = id;
    return id;
  }
  return parent;
}

void TgChat::Impl::FetchForumTopics(int64_t chat, std::string title, int32_t date, int64_t message, int32_t topic,
                                    uint64_t requestId, std::function<void()> p_Answered)
{
  const auto key = std::make_pair(chat, requestId);
  const bool first = !date && !message && !topic;
  if (first) {
    // The same pages are already on their way to this window.
    if (!m_TopicsFetching.insert(key).second) { if (p_Answered) p_Answered(); return; }
    m_TopicOffsets[key].clear();
  }
  // A repeated offset ends the read, so the forum counts as answered.
  if (!m_TopicOffsets[key].insert(std::make_tuple(date, message, topic)).second) { m_TopicsFetching.erase(key); m_TopicOffsets.erase(key); if (p_Answered) p_Answered(); return; }
  auto request = td::td_api::make_object<td::td_api::getForumTopics>(chat, "", date, message, topic, 100);
  SendQuery(std::move(request), [this, chat, title, key, requestId, first, p_Answered](Object object) {
    if (object->get_id() != td::td_api::forumTopics::ID) {
      m_TopicsFetching.erase(key); m_TopicOffsets.erase(key);
      // A failed page, a flood wait included, counts as answered, so the window still writes its list. This read of the
      // forum ends here: its other topics then join as Telegram reports a change to them.
      if (p_Answered) p_Answered();
      return;
    }
    auto result = td::move_tl_object_as<td::td_api::forumTopics>(object);
    auto names = std::make_shared<NewContactsNotify>(m_ProfileId);
    auto chats = std::make_shared<NewChatsNotify>(m_ProfileId);
    auto states = std::make_shared<ForumTopicStateNotify>(m_ProfileId);
    chats->success = true;
    names->requestId = requestId;
    chats->requestId = requestId;
    states->requestId = requestId;
    bool marked = false;
    const bool own = OwnOn();
    bool counted = false; // PCL-2294: a topic's counts or mute moved
    for (auto& topic : result->topics_) {
      if (!topic->info_) continue;
      const int32_t topicId = topic->info_->forum_topic_id_;
      counted = CountRead(chat, topicId, topic->unread_count_, topic->unread_mention_count_, topic->notification_settings_.get()) || counted;
      m_Counts[{chat, topicId}].readInbox = topic->last_read_inbox_message_id_;
      if (topic->last_message_) m_ForumNewest[chat] = std::max(m_ForumNewest[chat], topic->last_message_->id_);
      if (own && topic->unread_mention_count_ > 0) marked = OwnAdd(chat, topic->info_->forum_topic_id_, "unread mention count") || marked;
      ContactInfo contact;
      contact.id = ConversationId(chat, topic->info_->forum_topic_id_);
      contact.name = title + " > " + topic->info_->name_;
      names->contactInfos.push_back(contact);
      ChatInfo info;
      info.id = contact.id;
      info.isUnread = topic->unread_count_ > 0;
      info.isMuted = CountMuted(chat, topicId);
      info.isPinned = topic->is_pinned_;
      info.actualLastMessageTime = topic->last_message_ ? int64_t(topic->last_message_->date_) * 1000 : int64_t(topic->info_->creation_date_) * 1000;
      info.lastMessageTime = info.isPinned ? topic->order_ : info.actualLastMessageTime;
      if (topic->last_message_) { ChatMessage last; TdMessageConvert(*topic->last_message_, last); info.lastMessageText = (last.isOutgoing ? "You: " : "") + (last.text.empty() && !last.fileInfo.empty() ? "Attachment" : RichText::Preview(last.richText, last.text)); RichText::Message decoded; info.lastMessageNative = !(last.text.empty() && !last.fileInfo.empty()) && RichText::Decode(last.richText, decoded); }
      chats->chatInfos.push_back(info);
      states->closed[info.id] = topic->info_->is_closed_;
    }
    CallMessageHandler(names);
    CallMessageHandler(chats);
    if (!states->closed.empty()) CallMessageHandler(states);
    // The page's counts, to every window when one moved, otherwise to the window that asked (PCL-2294).
    auto counts = std::make_shared<ConversationCountsNotify>(m_ProfileId);
    counts->requestId = counted ? 0 : requestId;
    for (const auto& topic : result->topics_)
      if (topic->info_) counts->counts.push_back(CountEntry(chat, topic->info_->forum_topic_id_));
    if (!counts->counts.empty()) CallMessageHandler(counts);
    // A topic marked here is told to every window; otherwise the forum's record goes once per read, with its first page,
    // to the window that asked, beside the closed flags. Later changes reach every window when they happen (PCL-2436).
    if (marked) OwnSave();
    if (own && (first || marked)) OwnNotify(chat, marked ? 0 : requestId);
    if (!result->topics_.empty() && (result->next_offset_date_ || result->next_offset_message_id_ || result->next_offset_forum_topic_id_))
      FetchForumTopics(chat, title, result->next_offset_date_, result->next_offset_message_id_, result->next_offset_forum_topic_id_, requestId, p_Answered);
    else {
      m_TopicsFetching.erase(key); m_TopicOffsets.erase(key);
      if (OwnOn() && m_OwnStarted.insert(chat).second) OwnCheck(chat);
      if (p_Answered) p_Answered(); // the forum's last page
    }
  });
}

namespace
{
// A service message, such as "topic created" or a pin, is not writing in a topic (PCL-2436).
bool OwnIsService(const td::td_api::MessageContent* content)
{
  if (!content) return true;
  switch (content->get_id())
  {
    case td::td_api::messageForumTopicCreated::ID: case td::td_api::messageForumTopicEdited::ID:
    case td::td_api::messageForumTopicIsClosedToggled::ID: case td::td_api::messageForumTopicIsHiddenToggled::ID:
    case td::td_api::messagePinMessage::ID: case td::td_api::messageChatAddMembers::ID:
    case td::td_api::messageChatJoinByLink::ID: case td::td_api::messageChatJoinByRequest::ID:
    case td::td_api::messageChatDeleteMember::ID: case td::td_api::messageChatChangeTitle::ID:
    case td::td_api::messageChatChangePhoto::ID: case td::td_api::messageChatDeletePhoto::ID:
    case td::td_api::messageChatUpgradeTo::ID: case td::td_api::messageChatUpgradeFrom::ID:
    case td::td_api::messageBasicGroupChatCreate::ID: case td::td_api::messageSupergroupChatCreate::ID:
    case td::td_api::messageChatSetTheme::ID: case td::td_api::messageChatSetBackground::ID:
    case td::td_api::messageChatSetMessageAutoDeleteTime::ID: case td::td_api::messageChatBoost::ID:
    case td::td_api::messageChatHasProtectedContentToggled::ID: case td::td_api::messageChatOwnerLeft::ID:
    case td::td_api::messageChatOwnerChanged::ID: case td::td_api::messageScreenshotTaken::ID:
    case td::td_api::messageContactRegistered::ID: case td::td_api::messageCustomServiceAction::ID:
    case td::td_api::messageVideoChatScheduled::ID: case td::td_api::messageVideoChatStarted::ID:
    case td::td_api::messageVideoChatEnded::ID: case td::td_api::messageInviteVideoChatParticipants::ID:
    case td::td_api::messageBotWriteAccessAllowed::ID: case td::td_api::messageProximityAlertTriggered::ID:
      return true;
    default:
      return false;
  }
}

// The forum topic a supergroup message is in, or 0: TDLib gives every forum message one, the General topic's being 1.
int32_t OwnTopicOf(const td::td_api::message& message)
{
  if (message.chat_id_ > -1000000000000ll || !message.topic_id_ || message.topic_id_->get_id() != td::td_api::messageTopicForum::ID)
    return 0;
  return static_cast<const td::td_api::messageTopicForum&>(*message.topic_id_).forum_topic_id_;
}
}

void TgChat::Impl::OwnProof(const std::string& line)
{
#if HARBOR_OWN_TOPICS_PROOF
  // No message text: ids, topics, senders and kinds only.
  if (m_ProfileDir.empty()) return;
  const int fd = open((m_ProfileDir + "/own-topics-proof.log").c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
  if (fd < 0) return;
  const std::string row = std::to_string(TimeUtil::GetCurrentTimeMSec()) + "\t" + line + "\n";
  (void)!write(fd, row.data(), row.size());
  close(fd);
#else
  (void)line;
#endif
}

void TgChat::Impl::OwnLoad()
{
  m_OwnForums.clear();
  std::ifstream file(OwnPath());
  std::string line;
  // This code is the file's only writer, and a missing file is a profile not searched yet. One row per forum: chat,
  // complete, own search's covered, mention search's covered, own search's seen, mention search's seen, own topics
  // comma-separated. A pass under way is not kept (see OwnForum::passing).
  while (std::getline(file, line))
  {
    std::vector<std::string> fields;
    std::istringstream row(line);
    for (std::string field; std::getline(row, field, '\t');) fields.push_back(field);
    if (fields.size() == 6) fields.push_back(""); // no own topics yet
    OwnForum forum;
    const int64_t chat = std::stoll(fields[0]);
    forum.complete = fields[1] == "1";
    forum.covered[0] = std::stoll(fields[2]);
    forum.covered[1] = std::stoll(fields[3]);
    forum.seen[0] = std::stoll(fields[4]);
    forum.seen[1] = std::stoll(fields[5]);
    std::istringstream topics(fields[6]);
    for (std::string topic; std::getline(topics, topic, ',');) forum.mine.insert(std::stoi(topic));
    m_OwnForums[chat] = forum;
  }
}

void TgChat::Impl::OwnSave()
{
  std::string body;
  for (const auto& entry : m_OwnForums)
  {
    const auto& f = entry.second;
    std::string mine;
    for (auto topic : f.mine) mine += (mine.empty() ? "" : ",") + std::to_string(topic);
    body += std::to_string(entry.first) + '\t' + (f.complete ? "1" : "0") + '\t' + std::to_string(f.covered[0]) + '\t' +
      std::to_string(f.covered[1]) + '\t' + std::to_string(f.seen[0]) + '\t' + std::to_string(f.seen[1]) + '\t' + mine + '\n';
  }
  const auto path = OwnPath();
  const auto temporary = path + ".tmp";
  const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return;
  size_t offset = 0;
  while (offset < body.size())
  {
    const auto n = write(fd, body.data() + offset, body.size() - offset);
    if (n <= 0) break;
    offset += size_t(n);
  }
  if (close(fd) == 0 && offset == body.size()) rename(temporary.c_str(), path.c_str());
  else unlink(temporary.c_str());
}

void TgChat::Impl::OwnNotify(int64_t chat, uint64_t requestId)
{
  const auto found = m_OwnForums.find(chat);
  if (found == m_OwnForums.end()) return;
  auto notify = std::make_shared<ForumOwnTopicsNotify>(m_ProfileId);
  notify->requestId = requestId;
  notify->chatId = StrUtil::NumToHex(chat);
  notify->complete = found->second.complete;
  for (auto topic : found->second.mine) notify->topicIds.push_back(ConversationId(chat, topic));
  CallMessageHandler(notify);
}

bool TgChat::Impl::OwnAdd(int64_t chat, int32_t topic, const char* why)
{
  if (!topic || !m_OwnForums[chat].mine.insert(topic).second) return false;
  OWN_PROOF("mark\t" + std::to_string(chat) + "\t" + std::to_string(topic) + "\t" + why);
  return true;
}

void TgChat::Impl::OwnMark(int64_t chat, int32_t topic, const char* why)
{
  if (!OwnAdd(chat, topic, why)) return;
  OwnSave();
  OwnNotify(chat, 0);
}

// A new message while the backend runs: it moves the forum's newest message, and marks its topic when the account sent
// it or it mentions or replies to the account. No search is made.
void TgChat::Impl::OwnFromMessage(const td::td_api::message& message)
{
  const int32_t topic = OwnTopicOf(message);
  if (!topic || message.sending_state_) return;
  auto& newest = m_ForumNewest[message.chat_id_];
  newest = std::max(newest, message.id_);
  if (OwnIsService(message.content_.get())) return;
  if (message.is_outgoing_) OwnMark(message.chat_id_, topic, "new message sent by the account");
  else if (message.contains_unread_mention_) OwnMark(message.chat_id_, topic, "new message that mentions or replies to the account");
}

// Whether a pass beginning now runs this search: always until both searches have reached the forum's start once, then
// only when the forum's newest message is newer than it was when this search's last pass began, and newer than what
// the search covered.
bool TgChat::Impl::OwnNeeds(int64_t chat, int32_t kind)
{
  const auto& forum = m_OwnForums[chat];
  const int64_t newest = m_ForumNewest[chat];
  return !forum.complete || (newest > forum.seen[kind] && newest > forum.covered[kind]);
}

// Begins the search from the newest message: once the forum is complete it stops at the first message it already
// covered; until then it runs to the start of history, so a pass cut off by a restart misses nothing written meanwhile.
void TgChat::Impl::OwnBegin(int64_t chat, int32_t kind)
{
  auto& forum = m_OwnForums[chat];
  forum.kind = kind;
  forum.start = m_ForumNewest[chat];
  forum.floor = forum.complete ? forum.covered[kind] : 0;
  forum.top = 0;
  forum.from = 0;
  forum.paged = false;
}

// Queues a pass for the forum when it needs one: one under way in this run goes on where it stopped; otherwise each search whose
// last pass began before the forum's newest message, or every search until the forum's start was reached once. Called
// only when the forum's topics are first read in a run and when the connection is ready again after it was lost, so
// each forum gets each search at most once per start or reconnect, and only when the forum has a newer message.
void TgChat::Impl::OwnCheck(int64_t chat)
{
  auto& forum = m_OwnForums[chat];
  const int64_t newest = m_ForumNewest[chat];
  const char* what = "none";
  if (forum.passing) what = "resume";
  else if (OwnNeeds(chat, 0) || OwnNeeds(chat, 1))
  {
    what = forum.complete ? "catch-up" : "full";
    forum.passing = true;
    OwnBegin(chat, OwnNeeds(chat, 0) ? 0 : 1);
  }
  OWN_PROOF("check\t" + std::to_string(chat) + "\tnewest=" + std::to_string(newest) + "\tcovered_own=" +
           std::to_string(forum.covered[0]) + "\tcovered_mentions=" + std::to_string(forum.covered[1]) + "\tseen_own=" +
           std::to_string(forum.seen[0]) + "\tseen_mentions=" + std::to_string(forum.seen[1]) + "\tcomplete=" +
           (forum.complete ? "1" : "0") + "\t" + what);
  if (forum.passing && m_OwnQueued.insert({chat, OwnPassJob}).second) m_OwnQueue.push_back({chat, OwnPassJob});
  OwnPump();
}

void TgChat::Impl::OwnPump()
{
  if (m_OwnInFlight || !m_OwnReady || !m_SelfUserId) return;
  while (!m_OwnQueue.empty())
  {
    const auto job = m_OwnQueue.front();
    m_OwnQueue.pop_front();
    m_OwnQueued.erase(job);
    if (job.second != OwnPassJob) { if (CountReplyPage(job.first, job.second)) return; }
    else if (m_OwnForums[job.first].passing) { OwnPage(job.first); return; }
  }
}

void TgChat::Impl::OwnPage(int64_t chat)
{
  auto& forum = m_OwnForums[chat];
  const int32_t kind = forum.kind;
  // A catch-up's first request: the messages above where it stops, and that message itself (see OwnForum::paged).
  const bool window = forum.floor && !forum.from && !forum.paged;
  if (!forum.from && !forum.paged) forum.pages = forum.found = 0;
  auto request = td::td_api::make_object<td::td_api::searchChatMessages>();
  request->chat_id_ = chat;
  request->query_ = "";
  request->from_message_id_ = window ? forum.floor : forum.from;
  request->offset_ = window ? 1 - s_OwnPage : 0;
  request->limit_ = s_OwnPage;
  if (kind == 0) request->sender_id_ = td::td_api::make_object<td::td_api::messageSenderUser>(m_SelfUserId);
  else request->filter_ = td::td_api::make_object<td::td_api::searchMessagesFilterMention>();
  const auto head = [chat, kind] { return std::to_string(chat) + "\t" + (kind ? "mentions" : "own"); };
  OWN_PROOF("search\t" + head() + "\tfrom=" + std::to_string(request->from_message_id_) + "\toffset=" +
            std::to_string(request->offset_) + "\tfloor=" + std::to_string(forum.floor) + "\ttop=" + std::to_string(forum.top));
  m_OwnInFlight = true;
  SendQuery(std::move(request), [this, chat, kind, window, head](Object object)
  {
    m_OwnInFlight = false;
    auto& forum = m_OwnForums[chat];
    if (object->get_id() != td::td_api::foundChatMessages::ID)
    {
      // Progress stays where it stopped; the next start or reconnect asks again.
      if (HARBOR_OWN_TOPICS_PROOF && object->get_id() == td::td_api::error::ID)
      {
        const auto& failure = static_cast<const td::td_api::error&>(*object);
        OwnProof("error\t" + head() + "\t" + std::to_string(failure.code_) + " " + failure.message_);
      }
      OwnPump();
      return;
    }
    auto result = td::move_tl_object_as<td::td_api::foundChatMessages>(object);
    forum.pages++;
    forum.found += int32_t(result->messages_.size());
    bool reached = false, changed = false;
    int32_t newer = 0;
    for (const auto& message : result->messages_)
    {
      if (!message) continue;
      const int32_t topic = OwnTopicOf(*message);
      const bool service = OwnIsService(message->content_.get());
      const bool covered = forum.floor && message->id_ <= forum.floor;
      if (HARBOR_OWN_TOPICS_PROOF)
      {
        int64_t sender = 0;
        if (message->sender_id_ && message->sender_id_->get_id() == td::td_api::messageSenderUser::ID)
          sender = static_cast<const td::td_api::messageSenderUser&>(*message->sender_id_).user_id_;
        else if (message->sender_id_ && message->sender_id_->get_id() == td::td_api::messageSenderChat::ID)
          sender = static_cast<const td::td_api::messageSenderChat&>(*message->sender_id_).chat_id_;
        OwnProof("message\t" + head() + "\tid=" + std::to_string(message->id_) + "\ttopic=" + std::to_string(topic) + "\tsender=" +
                 std::to_string(sender) + "\tcontent=" + std::to_string(message->content_ ? message->content_->get_id() : 0) +
                 "\toutgoing=" + (message->is_outgoing_ ? "1" : "0") + "\t" +
                 (covered ? "skipped: already covered" : service ? "skipped: service message" : !topic ? "skipped: no topic" : "counted"));
      }
      if (covered) { reached = true; continue; }
      newer++;
      // The search has now returned every message of its kind down to here, service messages included.
      forum.top = std::max(forum.top, message->id_);
      if (!service && topic) changed = OwnAdd(chat, topic, kind ? "mentions search" : "own messages search") || changed;
    }
    // TDLib gives next_from_message_id for every page that holds a message, so it is 0 only on an empty page, and its
    // total_count is approximate: a search from the newest ends only on that empty page.
    const int64_t next = result->next_from_message_id_;
    const char* stop = nullptr;
    if (window) stop = newer < s_OwnPage - 1 ? "window held every newer message" : nullptr;
    else if (reached) stop = "covered message";
    else if (!next) stop = "start of history";
    else if (forum.floor && next <= forum.floor) stop = "next at or below covered";
    if (window && !stop)
    {
      forum.paged = true; // a full window: page from the newest down to where it stops
      forum.from = 0;
    }
    else if (stop)
    {
      OWN_PROOF("done\t" + head() + "\tpages=" + std::to_string(forum.pages) + "\tmessages=" + std::to_string(forum.found) +
                "\tstop=" + stop);
      // The search covers the newest message it returned, never the forum's newest (PCL-2436 comment bed28c2c).
      forum.covered[kind] = std::max(forum.covered[kind], forum.top);
      forum.seen[kind] = std::max(forum.seen[kind], forum.start);
      if (!kind && OwnNeeds(chat, 1)) OwnBegin(chat, 1);
      else
      {
        forum.passing = false;
        forum.start = forum.top = forum.floor = forum.from = 0;
        changed = changed || !forum.complete;
        forum.complete = true;
        OWN_PROOF("pass\t" + std::to_string(chat) + "\tcovered_own=" + std::to_string(forum.covered[0]) + "\tcovered_mentions=" +
                  std::to_string(forum.covered[1]) + "\tmine=" + std::to_string(forum.mine.size()));
      }
    }
    else forum.from = next;
    if (changed || stop) OwnSave();
    if (changed) OwnNotify(chat, 0);
    // The next page goes first, through the pump, which holds it while the connection is down.
    if (forum.passing && m_OwnQueued.insert({chat, OwnPassJob}).second) m_OwnQueue.push_front({chat, OwnPassJob});
    OwnPump();
  });
}

// PCL-2294 -----------------------------------------------------------------------------------------------------------

void TgChat::Impl::CountSettings(Counts& counts, const td::td_api::chatNotificationSettings* settings)
{
  if (!settings) return;
  counts.useDefaultMute = settings->use_default_mute_for_;
  counts.muteFor = settings->mute_for_;
}

// Whether the conversation is muted: by its own setting, or when it uses the default, for a topic by its forum's
// effective mute and for a chat by Telegram's default for its kind (TDLib's chatNotificationSettings).
bool TgChat::Impl::CountMuted(int64_t chat, int32_t topic)
{
  const auto found = m_Counts.find({chat, topic});
  if (found != m_Counts.end() && !found->second.useDefaultMute) return found->second.muteFor > 0;
  if (topic) return CountMuted(chat, 0);
  return found != m_Counts.end() && found->second.scope >= 0 && m_ScopeMuted[found->second.scope];
}

// A new mention count: the preview of the newest unread mention is forgotten, and searched again while the count is
// above 0. `first` treats the count as new. Returns whether the count moved.
bool TgChat::Impl::CountMentions(int64_t chat, int32_t topic, int32_t mentions, bool first)
{
  auto& counts = m_Counts[{chat, topic}];
  if (!first && counts.mentions == mentions) return false;
  counts.mentions = mentions;
  counts.reply.clear();
  counts.replyNative = false;
  ++counts.replySeq;
  counts.replyWanted = mentions > 0 && m_IncludeForumTopics && !(topic == 0 && counts.forum);
  if (counts.replyWanted)
  {
    const auto job = std::make_pair(chat, topic);
    if (m_OwnQueued.insert(job).second) m_OwnQueue.push_back(job);
    OwnPump();
  }
  return true;
}

// Records what a chat's details or a forum topic say. Returns whether what the windows are sent moved, or the
// conversation is new.
bool TgChat::Impl::CountRead(int64_t chat, int32_t topic, int32_t unread, int32_t mentions,
                             const td::td_api::chatNotificationSettings* settings)
{
  auto& counts = m_Counts[{chat, topic}];
  const bool first = !counts.known;
  const bool unreadMoved = counts.unread != unread;
  counts.known = true;
  counts.unread = unread;
  CountSettings(counts, settings);
  const bool mentionsMoved = CountMentions(chat, topic, mentions, first);
  return first || unreadMoved || mentionsMoved || CountMuted(chat, topic) != counts.sentMuted;
}

ConversationCounts TgChat::Impl::CountEntry(int64_t chat, int32_t topic)
{
  auto& counts = m_Counts[{chat, topic}];
  counts.sentMuted = CountMuted(chat, topic);
  ConversationCounts entry;
  entry.id = topic ? ConversationId(chat, topic) : StrUtil::NumToHex(chat);
  entry.unread = counts.unread;
  entry.mentions = counts.mentions;
  entry.muted = counts.sentMuted;
  entry.reply = counts.reply;
  entry.replyNative = counts.replyNative;
  return entry;
}

void TgChat::Impl::CountSend(int64_t chat, int32_t topic, uint64_t requestId)
{
  const auto found = m_Counts.find({chat, topic});
  if (found == m_Counts.end() || !found->second.known) return;
  auto notify = std::make_shared<ConversationCountsNotify>(m_ProfileId);
  notify->requestId = requestId;
  notify->counts.push_back(CountEntry(chat, topic));
  CallMessageHandler(notify);
}

// The chat's own mute setting, or its kind's default, changed. Its effective mute goes to the message cache, as the
// chat's setting always has, and to the windows with the chat's counts and those of each topic whose mute it moved.
void TgChat::Impl::CountMuteChanged(int64_t chat)
{
  const bool muted = CountMuted(chat, 0);
  LOG_TRACE("update mute notify %s %d", StrUtil::NumToHex(chat).c_str(), muted);
  std::shared_ptr<UpdateMuteNotify> updateMuteNotify = std::make_shared<UpdateMuteNotify>(m_ProfileId);
  updateMuteNotify->success = true;
  updateMuteNotify->chatId = StrUtil::NumToHex(chat);
  updateMuteNotify->isMuted = muted;
  CallMessageHandler(updateMuteNotify);

  auto notify = std::make_shared<ConversationCountsNotify>(m_ProfileId);
  std::vector<int32_t> moved;
  for (auto it = m_Counts.lower_bound({chat, 0}); it != m_Counts.end() && it->first.first == chat; ++it)
    if (it->second.known && it->second.sentMuted != CountMuted(chat, it->first.second)) moved.push_back(it->first.second);
  for (auto topic : moved) notify->counts.push_back(CountEntry(chat, topic));
  if (!notify->counts.empty()) CallMessageHandler(notify);
}

void TgChat::Impl::CountScopeMuted(int32_t scope, bool muted)
{
  if (m_ScopeMuted[scope] == muted) return;
  m_ScopeMuted[scope] = muted;
  std::vector<int64_t> chats;
  for (const auto& entry : m_Counts)
    if (!entry.first.second && entry.second.scope == scope && entry.second.useDefaultMute) chats.push_back(entry.first.first);
  for (auto chat : chats) CountMuteChanged(chat);
}

// A chat's new unread mention count. When a forum's count drops, a mention in one of its topics was read, and TDLib
// does not always say which: a mention read on another device moves the forum's count, while its topic's update
// comes only when TDLib holds that topic's record (ForumTopicManager::on_topic_mention_count_changed). So each of
// its topics that still counts a mention is asked again.
void TgChat::Impl::CountChatMentions(int64_t chat, int32_t mentions)
{
  const auto found = m_Counts.find({chat, 0});
  if (found == m_Counts.end() || !found->second.known) return;
  const int32_t before = found->second.mentions;
  const bool forum = found->second.forum;
  if (!CountMentions(chat, 0, mentions)) return;
  CountSend(chat, 0, 0);
  if (!forum || mentions >= before) return;
  std::vector<int32_t> topics;
  for (auto it = m_Counts.upper_bound({chat, 0}); it != m_Counts.end() && it->first.first == chat; ++it)
    if (it->second.known && it->second.mentions > 0) topics.push_back(it->first.second);
  for (auto topic : topics) CountTopicRead(chat, topic);
}

// Asks Telegram for one forum topic and sends its counts. A failed request leaves the last counts until the next
// update; there is no retry.
void TgChat::Impl::CountTopicRead(int64_t chat, int32_t topic)
{
  SendQuery(td::td_api::make_object<td::td_api::getForumTopic>(chat, topic), [this, chat, topic](Object object)
  {
    if (object->get_id() == td::td_api::forumTopic::ID)
    {
      const auto result = td::move_tl_object_as<td::td_api::forumTopic>(object);
      CountRead(chat, topic, result->unread_count_, result->unread_mention_count_, result->notification_settings_.get());
      m_Counts[{chat, topic}].readInbox = result->last_read_inbox_message_id_;
    }
    CountSend(chat, topic, 0);
  });
}

// One job of the own-topics queue: the conversation's newest unread mention or reply, one message, newest first.
// Returns false when it is no longer wanted, and the queue goes on.
bool TgChat::Impl::CountReplyPage(int64_t chat, int32_t topic)
{
  const auto found = m_Counts.find({chat, topic});
  if (found == m_Counts.end() || !found->second.replyWanted) return false;
  auto request = td::td_api::make_object<td::td_api::searchChatMessages>();
  request->chat_id_ = chat;
  if (topic) request->topic_id_ = td::td_api::make_object<td::td_api::messageTopicForum>(topic);
  request->query_ = "";
  request->from_message_id_ = 0;
  request->offset_ = 0;
  request->limit_ = 1;
  request->filter_ = td::td_api::make_object<td::td_api::searchMessagesFilterUnreadMention>();
  const uint32_t seq = found->second.replySeq;
  m_OwnInFlight = true;
  SendQuery(std::move(request), [this, chat, topic, seq](Object object)
  {
    m_OwnInFlight = false;
    auto& counts = m_Counts[{chat, topic}];
    // An answer to a search made before the mention count last moved is dropped; the newer search is queued.
    const bool current = counts.replySeq == seq;
    if (current) counts.replyWanted = false;
    if (object->get_id() == td::td_api::foundChatMessages::ID)
    {
      auto result = td::move_tl_object_as<td::td_api::foundChatMessages>(object);
      if (current && !result->messages_.empty() && result->messages_.front())
      {
        ChatMessage converted;
        TdMessageConvert(*result->messages_.front(), converted);
        const bool attachment = converted.text.empty() && !converted.fileInfo.empty();
        counts.reply = attachment ? std::string("Attachment") : RichText::Preview(converted.richText, converted.text);
        RichText::Message decoded;
        counts.replyNative = !attachment && RichText::Decode(converted.richText, decoded);
        if (!counts.reply.empty()) CountSend(chat, topic, 0);
      }
    }
    // Any other answer, an error such as a flood wait's 429 included, is dropped, as in OwnPage: no retry, no hold. The
    // preview stays empty and Duet shows the last message.
    OwnPump();
  });
  return true;
}

void TgChat::Impl::GetChatHistory(int64_t p_ChatId, int64_t p_FromMsgId, int32_t p_Offset, int32_t p_Limit,
                                  bool p_Sequence, const std::string& p_DisplayId, uint64_t p_RequestId)
{
  // *INDENT-OFF*
  Status::Set(m_ProfileId, Status::FlagFetching);
  auto query = TelegramForum::HistoryQuery(p_ChatId, p_FromMsgId, p_Offset, p_Limit, p_DisplayId);
  SendQuery(std::move(query),
  [this, p_ChatId, p_FromMsgId, p_Offset, p_Sequence, p_DisplayId, p_RequestId](Object object)
  {
    Status::Clear(m_ProfileId, Status::FlagFetching);

    if (object->get_id() == td::td_api::error::ID) {
      auto failure = std::make_shared<NewMessagesNotify>(m_ProfileId);
      failure->chatId = p_DisplayId.empty() ? StrUtil::NumToHex(p_ChatId) : p_DisplayId;
      failure->sequence = p_Sequence;
      failure->fromMsgId = p_FromMsgId ? StrUtil::NumToHex(p_FromMsgId) : "";
      failure->requestId = p_RequestId;
      CallMessageHandler(failure);
      return;
    }

    auto messages = td::move_tl_object_as<td::td_api::messages>(object);

    std::string display = p_DisplayId.empty() ? StrUtil::NumToHex(p_ChatId) : p_DisplayId;
    std::vector<ChatMessage> chatMessages;
    for (auto it = messages->messages_.begin(); it != messages->messages_.end(); ++it)
    {
      auto message = td::move_tl_object_as<td::td_api::message>(*it);
      if (message->sending_state_) continue; // pending ids change after delivery
      const auto messageChat = MessageChatId(*message);
      if (!p_Sequence && TopicNumber(messageChat)) display = messageChat;
      ChatMessage chatMessage;
      TdMessageConvert(*message, chatMessage);
      chatMessages.push_back(chatMessage);
    }

    std::shared_ptr<NewMessagesNotify> newMessagesNotify =
      std::make_shared<NewMessagesNotify>(m_ProfileId);
    newMessagesNotify->success = true;
    newMessagesNotify->chatId = display;
    newMessagesNotify->chatMessages = chatMessages;
    newMessagesNotify->fromMsgId = ((p_FromMsgId != 0) && (p_Offset == 0)) ? StrUtil::NumToHex(p_FromMsgId) : "";
    newMessagesNotify->sequence = p_Sequence;
    newMessagesNotify->requestId = p_RequestId;
    CallMessageHandler(newMessagesNotify);
  });
  // *INDENT-ON*
}

td::td_api::object_ptr<td::td_api::formattedText> TgChat::Impl::GetFormattedText(const std::string& p_Text)
{
  td::td_api::object_ptr<td::td_api::formattedText> formatted_text;

  static const bool markdownEnabled = (m_Config.Get("markdown_enabled") == "1");
  static const int32_t markdownVersion = (m_Config.Get("markdown_version") == "1") ? 1 : 2;
  if (markdownEnabled)
  {
    const std::string text = StrUtil::EscapeRawUrls(p_Text);

    auto textParseMarkdown =
      td::td_api::make_object<td::td_api::textParseModeMarkdown>(markdownVersion);
    auto parseTextEntities =
      td::td_api::make_object<td::td_api::parseTextEntities>(text,
                                                             std::move(textParseMarkdown));
    td::Client::Request parseRequest{ 1, std::move(parseTextEntities) };
    auto parseResponse = td::Client::execute(std::move(parseRequest));
    if (parseResponse.object->get_id() == td::td_api::formattedText::ID)
    {
      formatted_text =
        td::td_api::move_object_as<td::td_api::formattedText>(parseResponse.object);
    }
  }

  if (!formatted_text)
  {
    formatted_text = td::td_api::make_object<td::td_api::formattedText>();
    formatted_text->text_ = p_Text;
  }

  return formatted_text;
}

td::td_api::object_ptr<td::td_api::inputMessageText> TgChat::Impl::GetMessageText(const std::string& p_Text)
{
  auto message_content = td::td_api::make_object<td::td_api::inputMessageText>();

  static const bool linkSendPreview = AppConfig::GetBool("link_send_preview");
  auto link_preview_options = td::td_api::make_object<td::td_api::linkPreviewOptions>();
  link_preview_options->is_disabled_ = !linkSendPreview;
  message_content->link_preview_options_ = std::move(link_preview_options);

  message_content->text_ = GetFormattedText(p_Text);
  return message_content;
}

std::string TgChat::Impl::ConvertMarkdownV2ToV1(const std::string& p_Str)
{
  auto ReplaceV2Markup = [](const std::string& p_Text) -> std::string
  {
    std::string text = p_Text;
    StrUtil::ReplaceString(text, "**", "*");
    StrUtil::ReplaceString(text, "__", "_");
    StrUtil::ReplaceString(text, "~~", "~");
    return text;
  };

  auto ReplaceV2MarkupOutsideUrls = [&](const std::string& p_Text) -> std::string
  {
    std::string rv;
    std::string str = p_Text;
    std::regex rg("(http|https):\\/\\/([^\\s]+)");
    std::smatch sm;
    while (regex_search(str, sm, rg))
    {
      rv += ReplaceV2Markup(sm.prefix().str()); // text non-match
      rv += sm.str(); // url match
      str = sm.suffix().str();
    }

    rv += ReplaceV2Markup(str); // text non-match
    return rv;
  };

  // code spans and pre blocks emitted by getMarkdownText hold literal text, keep them verbatim
  std::string rv;
  size_t pos = 0;
  while (pos < p_Str.size())
  {
    const size_t tick = p_Str.find('`', pos);
    if (tick == std::string::npos)
    {
      rv += ReplaceV2MarkupOutsideUrls(p_Str.substr(pos));
      break;
    }

    rv += ReplaceV2MarkupOutsideUrls(p_Str.substr(pos, tick - pos));
    const std::string fence = (p_Str.compare(tick, 3, "```") == 0) ? "```" : "`";
    const size_t close = p_Str.find(fence, tick + fence.size());
    if (close == std::string::npos)
    {
      rv += ReplaceV2MarkupOutsideUrls(p_Str.substr(tick));
      break;
    }

    rv += p_Str.substr(tick, close + fence.size() - tick);
    pos = close + fence.size();
  }

  return rv;
}

void TgChat::Impl::SetProtocolUiControl(bool p_IsTakeControl)
{
  LOG_TRACE("set protocol ui control %d", p_IsTakeControl);
  std::shared_ptr<ProtocolUiControlNotify> protocolUiControlNotify =
    std::make_shared<ProtocolUiControlNotify>(m_ProfileId);
  protocolUiControlNotify->isTakeControl = p_IsTakeControl;
  CallMessageHandler(protocolUiControlNotify);
  if (protocolUiControlNotify->cancellable) m_AuthInputCancellable = true;

  // if attempting to take control, but failed to do so, keep retrying
  while (p_IsTakeControl && !protocolUiControlNotify->isTakeControl && !protocolUiControlNotify->cancelled)
  {
    TimeUtil::Sleep(0.500);
    LOG_TRACE("set protocol ui control retry");
    protocolUiControlNotify->isTakeControl = p_IsTakeControl;
    CallMessageHandler(protocolUiControlNotify);
    if (protocolUiControlNotify->cancellable) m_AuthInputCancellable = true;
  }

  if (protocolUiControlNotify->cancelled) m_Running = false;
  TimeUtil::Sleep(0.100); // wait more than GetKey timeout
}

std::string TgChat::Impl::GetProfilePhoneNumber()
{
  std::vector<std::string> profileInfo = StrUtil::Split(m_ProfileId, '_');
  if (profileInfo.size() == 2)
  {
    return profileInfo.at(1);
  }

  return "";
}

void TgChat::Impl::GetMsgReactions(td::td_api::object_ptr<td::td_api::messageInteractionInfo>& p_InteractionInfo,
                                   Reactions& p_Reactions)
{
  p_Reactions.needConsolidationWithCache = true;
  p_Reactions.replaceCount = true;
  auto messageReactions = td::move_tl_object_as<td::td_api::messageReactions>(p_InteractionInfo->reactions_);
  if (messageReactions)
  {
    for (auto it = messageReactions->reactions_.begin(); it != messageReactions->reactions_.end(); ++it)
    {
      auto messageReaction = td::move_tl_object_as<td::td_api::messageReaction>(*it);
      if (messageReaction->type_->get_id() != td::td_api::reactionTypeEmoji::ID) continue;

      auto reactionTypeEmoji = td::move_tl_object_as<td::td_api::reactionTypeEmoji>(messageReaction->type_);
      if (reactionTypeEmoji)
      {
        p_Reactions.emojiCounts[reactionTypeEmoji->emoji_] = messageReaction->total_count_;

        const int64_t usedSenderId =
          GetSenderId(td::move_tl_object_as<td::td_api::MessageSender>(messageReaction->used_sender_id_));
        if (IsSelf(usedSenderId))
        {
          p_Reactions.senderEmojis[s_ReactionsSelfId] = reactionTypeEmoji->emoji_;
        }
        else
        {
          for (auto sit = messageReaction->recent_sender_ids_.begin();
               sit != messageReaction->recent_sender_ids_.end(); ++sit)
          {
            const int64_t senderId = GetSenderId(td::move_tl_object_as<td::td_api::MessageSender>(*sit));
            if (IsSelf(senderId))
            {
              p_Reactions.senderEmojis[s_ReactionsSelfId] = reactionTypeEmoji->emoji_;
              break;
            }
          }
        }
      }
    }
  }
}

void TgChat::Impl::GetReactionsEmojis(td::td_api::object_ptr<td::td_api::availableReactions>& p_AvailableReactions,
                                      std::set<std::string>& p_Emojis)
{
  auto ReactionsArrayToEmojiSet =
    [](td::td_api::array<td::td_api::object_ptr<td::td_api::availableReaction>>& p_ReactionsArray,
       std::set<std::string>& p_EmojiSet)
  {
    for (auto it = p_ReactionsArray.begin(); it != p_ReactionsArray.end(); ++it)
    {
      if ((*it)->type_->get_id() != td::td_api::reactionTypeEmoji::ID) continue;

      auto reactionTypeEmoji = td::move_tl_object_as<td::td_api::reactionTypeEmoji>((*it)->type_);
      if (reactionTypeEmoji)
      {
        p_EmojiSet.insert(reactionTypeEmoji->emoji_);
      }
    }
  };

  p_Emojis.clear();
  ReactionsArrayToEmojiSet(p_AvailableReactions->top_reactions_, p_Emojis);
  ReactionsArrayToEmojiSet(p_AvailableReactions->recent_reactions_, p_Emojis);
  ReactionsArrayToEmojiSet(p_AvailableReactions->popular_reactions_, p_Emojis);
}

int64_t TgChat::Impl::GetDummyUserId(const std::string& p_Name)
{
  uint64_t id = static_cast<uint64_t>(std::hash<std::string>{ }(p_Name)) & 0x00ffffffffffffff;
  id |= (1ll << 60); // tdlib userid use int53, set bit to ensure no clash
  return id;
}

void TgChat::Impl::UpdateLastReadOutboxMessage(int64_t p_ChatId, int64_t p_LastReadMsgId)
{
  m_LastReadOutboxMessage[p_ChatId] = p_LastReadMsgId;

  std::set<int64_t>& unreadMessages = m_UnreadOutboxMessages[p_ChatId];
  if (!unreadMessages.empty())
  {
    for (auto it = unreadMessages.begin(); it != unreadMessages.end(); /* inc in loop */)
    {
      if (*it <= p_LastReadMsgId)
      {
        std::shared_ptr<NewMessageStatusNotify> newMessageStatusNotify =
          std::make_shared<NewMessageStatusNotify>(m_ProfileId);
        newMessageStatusNotify->chatId = StrUtil::NumToHex(p_ChatId);
        newMessageStatusNotify->msgId = StrUtil::NumToHex(*it);
        newMessageStatusNotify->isRead = true;
        CallMessageHandler(newMessageStatusNotify);

        it = unreadMessages.erase(it);
      }
      else
      {
        it = std::next(it);
      }
    }
  }
}

void TgChat::Impl::UpdateLastReadInboxMessage(int64_t p_ChatId, int64_t p_LastReadMsgId)
{
  m_LastReadInboxMessage[p_ChatId] = p_LastReadMsgId;

  std::set<int64_t>& unreadMessages = m_UnreadInboxMessages[p_ChatId];
  if (!unreadMessages.empty())
  {
    for (auto it = unreadMessages.begin(); it != unreadMessages.end(); /* inc in loop */)
    {
      if (*it <= p_LastReadMsgId)
      {
        std::shared_ptr<NewMessageStatusNotify> newMessageStatusNotify =
          std::make_shared<NewMessageStatusNotify>(m_ProfileId);
        newMessageStatusNotify->chatId = StrUtil::NumToHex(p_ChatId);
        newMessageStatusNotify->msgId = StrUtil::NumToHex(*it);
        newMessageStatusNotify->isRead = true;
        CallMessageHandler(newMessageStatusNotify);

        it = unreadMessages.erase(it);
      }
      else
      {
        it = std::next(it);
      }
    }
  }
}

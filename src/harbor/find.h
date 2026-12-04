#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

// Find in the open conversation (PCL-1969): the line at the top of the chat that ⌘F opens. Telegram's
// own search of the conversation supplies the matches, newest first; this part keeps them and the
// one the reader has reached. Enter steps to the next older match, Shift+Enter back to the newer one.
class HarborFind
{
public:
  bool open = false;
  std::string key;     // the conversation find was opened in
  std::wstring query;
  int64_t token = 0;   // the search waiting for its answer; 0 when none is
  bool failed = false;
  int32_t total = 0;   // Telegram's count of matches in the whole conversation
  std::vector<std::string> matches; // message ids, newest first
  int index = -1;      // the match reached: 0 is the newest; -1 before the first Enter

  void Open(const std::string& conversation)
  {
    *this = HarborFind();
    open = true;
    key = conversation;
  }
  // A new query forgets the old matches until its own answer comes.
  void Ask(int64_t searchToken)
  {
    token = query.empty() ? 0 : searchToken;
    failed = false;
    total = 0;
    matches.clear();
    index = -1;
  }
  bool Answer(int64_t searchToken, bool success, int32_t count, std::vector<std::string> ids)
  {
    if (!open || !token || searchToken != token) return false;
    token = 0;
    failed = !success;
    matches = success ? std::move(ids) : std::vector<std::string>();
    total = std::max<int32_t>(count, int32_t(matches.size()));
    index = -1;
    return true;
  }
  // The match one step older than the one reached, or the newest on the first Enter; empty at the oldest.
  std::string Older()
  {
    if (index + 1 >= int(matches.size())) return {};
    return matches[++index];
  }
  std::string Newer()
  {
    if (index <= 0) return {};
    return matches[--index];
  }
  std::string Reached() const { return index >= 0 && index < int(matches.size()) ? matches[index] : std::string(); }
  // The count on the right of the find line: "6 matches" while typing, "4 of 6" once a match is reached.
  std::wstring Count() const
  {
    if (query.empty()) return L"";
    if (token) return L"Searching…";
    if (failed) return L"Search failed";
    if (matches.empty()) return L"No matches";
    if (index < 0) return std::to_wstring(total) + (total == 1 ? L" match" : L" matches");
    return std::to_wstring(index + 1) + L" of " + std::to_wstring(total);
  }
  // The keys, written as keys in brackets, as Harbor's Commands hint is, so "Enter" reads as the key
  // and "older" as where it goes. The longest form that fits the room is used.
  static std::wstring Keys(int room)
  {
    for (const auto* keys : { L"[Enter] older match · [⇧Enter] newer", L"[Enter] older · [⇧Enter] newer",
                              L"[Enter] older" })
      if (int(std::wstring(keys).size()) <= room) return keys;
    return L"";
  }
};

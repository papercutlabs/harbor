#pragma once
// Mentioning a group member from the composer: which members a typed "@query" suggests, the text a
// chosen member inserts, and, at send, which "@Name" or "@[Name With Spaces]" in the draft name a member.
// The inserted form is the one TgChat's PreprocessMentionText turns into a mention by user id.
#include <cwctype>
#include <map>
#include <string>
#include <vector>

namespace HarborMention
{
struct Member
{
  std::string id;
  std::wstring name, username;
};
inline std::wstring
Fold(std::wstring s)
{
  for (auto& ch : s) ch = towlower(ch);
  return s;
}
// Case-insensitive: the query begins the username, the display name, or any word of the display name.
inline bool
Matches(const std::wstring& query, const Member& m)
{
  const auto q = Fold(query);
  if (q.empty()) return true;
  const auto name = Fold(m.name);
  if (Fold(m.username).compare(0, q.size(), q) == 0) return true;
  for (size_t at = 0; at < name.size(); ++at)
    if ((at == 0 || iswspace(name[at - 1])) && name.compare(at, q.size(), q) == 0) return true;
  return false;
}
inline std::wstring
Token(const std::wstring& name)
{
  for (auto ch : name)
    if (iswspace(ch) || ch == L'@' || ch == L'[' || ch == L']') return L"@[" + name + L"]";
  return L"@" + name;
}
// The draft's mentions of members by display name, as nchat's ParseMentions reads them.
inline std::map<std::string, std::string>
Parse(const std::string& text, const std::map<std::string, std::string>& nameToId)
{
  std::map<std::string, std::string> mentions;
  for (size_t pos = text.find('@'); pos != std::string::npos; pos = text.find('@', pos + 1))
  {
    std::string name;
    if (pos + 1 < text.size() && text[pos + 1] == '[')
    {
      const auto close = text.find(']', pos + 2);
      if (close != std::string::npos) name = text.substr(pos + 2, close - pos - 2);
    }
    else
    {
      size_t end = pos + 1;
      while (end < text.size() && text[end] != ' ' && text[end] != '\n' && text[end] != '\t' && text[end] != '@') ++end;
      name = text.substr(pos + 1, end - pos - 1);
      while (!name.empty() && !nameToId.count(name) && std::string(".,!?:;").find(name.back()) != std::string::npos)
        name.pop_back();
    }
    auto it = nameToId.find(name);
    if (it != nameToId.end()) mentions[name] = it->second;
  }
  return mentions;
}
}

#pragma once
#include <cctype>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <vector>

// Duet's window slots are not conversations. The slot-numbered state files (harbor-state.1, .2, ...)
// that Harbor wrote before Duet keyed a draft on its chat can hold a draft or a staged attachment for
// a chat the slot no longer shows, so Duet never loads them. They are moved, not deleted, once.
namespace HarborSlotState
{
inline const char* ArchiveName() { return "archive/duet-slot-numbered-state-before-chat-keyed-drafts"; }

// Whether a Duet window with this chat (empty when no chat is assigned) keeps saved state, and where.
inline std::string DuetPath(const std::string& p_Dir, const std::string& p_Chat, const std::string& p_ChatHex)
{
  return p_Chat.empty() ? std::string() : p_Dir + "/harbor-state.duet-" + p_ChatHex;
}

inline bool IsSlotFile(const std::string& p_Name)
{
  static const std::string prefix = "harbor-state.";
  if (p_Name.size() <= prefix.size() || p_Name.compare(0, prefix.size(), prefix) != 0) return false;
  for (size_t i = prefix.size(); i < p_Name.size(); ++i)
    if (!isdigit(static_cast<unsigned char>(p_Name[i]))) return false;
  return true;
}

// Moves every slot-numbered state file into <dir>/<ArchiveName()>. Runs once: when that folder
// already exists it does nothing. Returns the number of files moved.
inline size_t Archive(const std::string& p_Dir)
{
  const std::string folder = p_Dir + "/" + ArchiveName();
  const auto parent = folder.substr(0, folder.rfind('/'));
  mkdir(parent.c_str(), 0700);
  if (mkdir(folder.c_str(), 0700) != 0) return 0;
  std::vector<std::string> names;
  if (DIR* dir = opendir(p_Dir.c_str()))
  {
    while (const dirent* entry = readdir(dir))
      if (IsSlotFile(entry->d_name)) names.push_back(entry->d_name);
    closedir(dir);
  }
  size_t moved = 0;
  for (const auto& name : names)
    if (rename((p_Dir + "/" + name).c_str(), (folder + "/" + name).c_str()) == 0) ++moved;
  return moved;
}
}

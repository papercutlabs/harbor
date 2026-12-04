#include "harbor.h"
#include "restart.h"
#include "session.h"
#include "sessiongeneration.h"
#include "apputil.h"
#include <iostream>
#include "fileutil.h"
#include "strutil.h"
#include "update.h"
#include "trace.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
std::string Directory()
{
  const char* home = getenv("HOME");
  if (!home || !*home) return {};
  return std::string(home) + "/.office/harbor-windows";
}
bool PrivateDirectory(const std::string& path)
{
  struct stat info{};
  return lstat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode) && info.st_uid == geteuid() && !(info.st_mode & 077);
}
std::string RandomId()
{
  std::array<unsigned char, 16> bytes{};
  const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return {};
  const auto count = read(fd, bytes.data(), bytes.size());
  close(fd);
  if (count != ssize_t(bytes.size())) return {};
  const char* hex = "0123456789abcdef";
  std::string id;
  for (auto value : bytes) { id += hex[value >> 4]; id += hex[value & 15]; }
  return id;
}
}
void Harbor::RegisterRestart()
{
  const char* home = getenv("HOME");
  if (!home || !*home) return;
  const auto parent = std::string(home) + "/.office";
  mkdir(parent.c_str(), 0700);
  // Existing Office configuration may be readable; only this dedicated registry must be private.
  struct stat info{};
  if (lstat(parent.c_str(), &info) || !S_ISDIR(info.st_mode) || info.st_uid != geteuid() || (info.st_mode & 022)) return;
  const auto directory = Directory();
  mkdir(directory.c_str(), 0700);
  if (!PrivateDirectory(directory)) return;
  const auto id = RandomId();
  if (id.empty()) return;
  m_RestartRegistration = directory + "/" + std::to_string(getpid()) + "-" + id;
  const int fd = open(m_RestartRegistration.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) { m_RestartRegistration.clear(); return; }
  const auto data = "pcl.harbor.window.v1\t" + std::to_string(getpid()) + "\t" + HarborUpdate::Version() + "\t" + StrUtil::StrToHex(FileUtil::GetSelfPath()) + "\n";
  const bool ok = write(fd, data.data(), data.size()) == ssize_t(data.size());
  close(fd);
  if (!ok) UnregisterRestart();
}
void Harbor::UnregisterRestart()
{
  if (m_RestartRegistration.empty()) return;
  unlink((m_RestartRegistration + ".restart").c_str());
  unlink(m_RestartRegistration.c_str());
  m_RestartRegistration.clear();
}
void Harbor::TryRestartAll()
{
  if (m_RestartRegistration.empty()) return;
  const auto path = m_RestartRegistration + ".restart";
  const bool stagedImages = std::any_of(m_Chats.begin(), m_Chats.end(), [](const auto& chat) {
    return !chat.second.draftImages.empty();
  });
  const char* blocked = m_InDeskView || m_InColdDeskView ? "desk-view" : m_AuthSuspended || !m_AuthOwner.empty() ? "authentication" :
    m_ControlPending || m_ControlReply >= 0 ? "addressed-route" : m_InitialRouteUntil || !m_RestoreChat.empty() ? "chat-restore" :
    m_MouseDown ? "mouse-gesture" : stagedImages || (!m_Attachments.empty() && (m_Menu == "attachments" || m_Menu == "preview")) ? "attachments" :
    Current() && !Current()->visit.empty() ? "message-visit" : nullptr;
  if (blocked)
  {
    if (access(path.c_str(), F_OK) == 0)
    {
      if (m_RestartDeferred != blocked) HarborTrace::Event("ui.restart.deferred", {{"reason", blocked}});
      m_RestartDeferred = blocked;
    }
    else m_RestartDeferred.clear();
    return;
  }
  m_RestartDeferred.clear();
  const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
  if (fd < 0) return;
  struct stat info{};
  std::array<char, 8193> bytes{};
  ssize_t count = -1;
  if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == geteuid() && !(info.st_mode & 077) && info.st_size > 0 && info.st_size <= 8192)
    count = read(fd, bytes.data(), bytes.size());
  close(fd);
  if (count <= 0 || count != info.st_size) return;
  const std::string data(bytes.data(), count), prefix = "pcl.harbor.restart.v1\t";
  if (data.compare(0, prefix.size(), prefix) || data.back() != '\n') return;
  const auto target = data.substr(prefix.size(), data.size() - prefix.size() - 1);
  if (target.empty() || target[0] != '/' || target.find_first_of("\r\n\t") != std::string::npos || access(target.c_str(), X_OK)) return;
  struct stat executable{};
  if (stat(target.c_str(), &executable) || !S_ISREG(executable.st_mode) || executable.st_uid != geteuid() || (executable.st_mode & 022)) return;
  // Numeric slots can be reacquired in a different order when several UIs exec together.
  // A private identity resumes this window's own state irrespective of the next numeric slot.
  if (m_RestartStateId.empty()) m_RestartStateId = RandomId();
  m_ManualRestart = true;
  if (m_RestartStateId.empty() || !SaveState(true))
  {
    m_ManualRestart = false;
    Notify("Update waiting: this window could not save its state");
    return;
  }
  setenv("HARBOR_RESTART_STATE_ID", m_RestartStateId.c_str(), 1);
  if (!m_BackendGeneration.empty()) setenv("HARBOR_RESTART_OLD_GENERATION", m_BackendGeneration.c_str(), 1);
  else unsetenv("HARBOR_RESTART_OLD_GENERATION");
  struct stat socket{};
  if (lstat(HarborSession::SocketPath(FileUtil::GetApplicationDir()).c_str(), &socket) == 0 && S_ISSOCK(socket.st_mode))
  {
    const auto identity = std::to_string(socket.st_dev) + ":" + std::to_string(socket.st_ino);
    setenv("HARBOR_RESTART_OLD_SOCKET", identity.c_str(), 1);
  }
  HarborTrace::Event("ui.restart.all", {{"executable", target}});
  HarborUpdate::RestartTarget() = target;
  m_Running = false;
}
void Harbor::UpdateAll()
{
  // Reuse Office's installed argv even when the running Desk still writes an older menu.
  // Fixed argv, never a shell command; the existing Desk entry identifies its own Office.
  const char* configured = getenv("HARBOR_DESK_COMMANDS");
  const char* home = getenv("HOME");
  const std::string path = configured && *configured ? configured : home ? std::string(home) + "/.office/desk/harbor-desk-commands" : "";
  std::ifstream input(path);
  std::string line;
  while (std::getline(input, line))
  {
    std::vector<std::string> fields;
    std::istringstream row(line);
    std::string field;
    while (std::getline(row, field, '\t')) fields.push_back(field);
    if (fields.size() >= 7 && !fields[2].empty() && !fields[3].empty() && fields[4] == "desk" && fields[5] == "--view")
    {
      CloseMenu();
      DeskHandoff({fields[2], fields[3], "update", "--restart-harbor"});
      return;
    }
  }
  Notify("Start office desk once to enable Harbor updates");
}

bool HarborRestart::WaitForBackend(const std::string& appDir)
{
  const char* value = getenv("HARBOR_RESTART_OLD_SOCKET");
  if (!value || !*value) return true;
  const std::string identity = value;
  unsetenv("HARBOR_RESTART_OLD_SOCKET");
  const char* generationValue = getenv("HARBOR_RESTART_OLD_GENERATION");
  const std::string oldGeneration = generationValue ? generationValue : "";
  unsetenv("HARBOR_RESTART_OLD_GENERATION");
  if (!oldGeneration.empty() && !HarborSessionGeneration::Valid(oldGeneration)) return false;
  if (identity.find_first_not_of("0123456789:") != std::string::npos) return false;
  const auto path = HarborSession::SocketPath(appDir);
  bool said = false;
  while (!AppUtil::IsTerminateRequested())
  {
    struct stat socket{};
    if (lstat(path.c_str(), &socket) != 0) return errno == ENOENT;
    if (!S_ISSOCK(socket.st_mode) || socket.st_uid != geteuid()) return false;
    const auto current = std::to_string(socket.st_dev) + ":" + std::to_string(socket.st_ino);
    if (current != identity) return true; // another updated window already started the new backend
    std::string generation;
    if (!HarborSessionGeneration::Read(appDir, socket, generation)) return false;
    // New exporters name the backend lifetime they left. Installed legacy exporters name
    // only dev:ino: a live generation publisher cannot be their old, pre-generation backend.
    // Stale records never authorize either transition because their lifetime lock is gone.
    if (!generation.empty() && generation != oldGeneration) return true;
    if (!said)
    {
      HarborTrace::Event("ui.restart.waiting-backend", {{"old_socket", identity}, {"current_socket", current}, {"old_generation", oldGeneration}, {"current_generation", generation}});
      std::cout << "Updating Harbor: waiting for the other windows to finish leaving the old version.\n"
                   "Finish any pending command, sign-in or attachment action to continue.\n" << std::flush;
      said = true;
    }
    usleep(20000);
  }
  return false;
}

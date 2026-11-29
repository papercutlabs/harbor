#include "slotstate.h"
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unistd.h>

static void Write(const std::string& path, const std::string& body) { std::ofstream(path) << body; }
static std::string Read(const std::string& path) { std::ifstream in(path); std::stringstream s; s << in.rdbuf(); return s.str(); }
static bool Exists(const std::string& path) { return access(path.c_str(), F_OK) == 0; }

int main()
{
  char templ[] = "/tmp/harbor-slotstate-XXXXXX";
  const std::string dir = mkdtemp(templ);
  // Old state from Duet 0.1.8: a draft and a staged image under slots 1 and 2.
  Write(dir + "/harbor-state.1", "old draft\n");
  Write(dir + "/harbor-state.2", "images staged.png\n");
  Write(dir + "/harbor-state", "classic slot 0\n");
  Write(dir + "/harbor-state.duet-ab", "kept for its chat\n");

  // An unassigned slot has no state file to read or write, whatever slot files exist.
  assert(HarborSlotState::DuetPath(dir, "", "").empty());
  assert(HarborSlotState::DuetPath(dir, "chat", "ab") == dir + "/harbor-state.duet-ab");

  assert(HarborSlotState::Archive(dir) == 2);
  const auto archive = dir + "/" + HarborSlotState::ArchiveName();
  assert(!Exists(dir + "/harbor-state.1") && !Exists(dir + "/harbor-state.2"));
  assert(Read(archive + "/harbor-state.1") == "old draft\n");
  assert(Read(archive + "/harbor-state.2") == "images staged.png\n");
  assert(Read(dir + "/harbor-state") == "classic slot 0\n");
  assert(Read(dir + "/harbor-state.duet-ab") == "kept for its chat\n");

  // Once only: a later slot file is left where it is.
  Write(dir + "/harbor-state.3", "later\n");
  assert(HarborSlotState::Archive(dir) == 0 && Exists(dir + "/harbor-state.3"));
  assert(!HarborSlotState::IsSlotFile("harbor-state.surface-1") && !HarborSlotState::IsSlotFile("harbor-state.1.tmp"));
  for (const auto& file : {"harbor-state", "harbor-state.3", "harbor-state.duet-ab"}) unlink((dir + "/" + file).c_str());
  for (const auto& file : {"harbor-state.1", "harbor-state.2"}) unlink((archive + "/" + file).c_str());
  rmdir(archive.c_str());
  rmdir((dir + "/archive").c_str());
  return rmdir(dir.c_str());
}

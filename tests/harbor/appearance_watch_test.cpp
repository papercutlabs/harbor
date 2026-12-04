// A saved appearance file, whether replaced by a rename (as editors and Harbor save) or written in place,
// is reported as a change at once, and reading it gives the new look.
#include "appearance.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>

using namespace HarborAppearance;

static void
Save(const std::string& path, const std::string& text)
{
  std::ofstream(path, std::ios::trunc) << text;
}

int
main()
{
  char pattern[] = "/tmp/harbor-appearance-XXXXXX";
  const std::string directory = mkdtemp(pattern);
  const std::string path = directory + "/" + FileName;
  Save(path, "{}");
  Watch watch;
  watch.Start(directory);
  assert(!watch.Changed());
  Save(path + ".new", R"({ "cards": { "step": 1 } })");
  rename((path + ".new").c_str(), path.c_str());
  assert(watch.Changed());
  std::vector<std::string> errors;
  std::ifstream in(path);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  assert(Parse(text, Look(), errors).steps.cards == 1 && errors.empty());
  Save(path, R"({ "cards": { "step": 2 } })");
  assert(watch.Changed());
  unlink(path.c_str());
  rmdir(directory.c_str());
  std::puts("PASS a saved appearance file is reported at once, renamed or written in place");
}

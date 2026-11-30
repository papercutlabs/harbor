// A value the appearance file may not hold is refused by name, with what is allowed, and that key keeps
// its last good value while the file's good keys still apply. A hex colour is never allowed.
#include "appearance.h"
#include <cassert>
#include <cstdio>

using namespace HarborAppearance;

int
main()
{
  Look last;
  last.outline = true;
  last.outlineInk = HarborTheme::BrightBlack;
  std::vector<std::string> errors;
  const auto look = Parse(R"({ "messages": "plain", "input": { "outline": "yes", "outlineInk": "#ff0000", "fillStep": 2 } })",
                          last, errors);
  assert(look.messages == 1 && look.steps.field == 2);
  assert(look.outline && look.outlineInk == HarborTheme::BrightBlack);
  assert(errors.size() == 2);
  assert(errors[0] == "input.outline: \"yes\" refused; use true or false. Kept true.");
  assert(errors[1].find("input.outlineInk: \"#ff0000\" refused; use a theme palette name") == 0 &&
         errors[1].find("not hex. Kept \"bright-black\".") != std::string::npos);
  std::puts("PASS a refused value names its key and what is allowed, and keeps its last good value");
}

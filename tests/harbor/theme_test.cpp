// Every colour role resolves to a terminal palette entry (an ANSI index 0-15 or the default -1),
// never to RGB, whatever surfaces the terminal's reported theme chooses.
#include "theme.h"
#include <cassert>
#include <cstdio>

using namespace HarborTheme;

int
main()
{
  Reported tokyoNight;
  tokyoNight.fill(-1);
  const int ansi[16] = { 0x15161e, 0xf7768e, 0x9ece6a, 0xe0af68, 0x7aa2f7, 0xbb9af7, 0x7dcfff, 0xa9b1d6,
                         0x414868, 0xf7768e, 0x9ece6a, 0xe0af68, 0x7aa2f7, 0xbb9af7, 0x7dcfff, 0xc0caf5 };
  for (int i = 0; i < 16; ++i)
    tokyoNight[i] = ansi[i];
  tokyoNight[16] = 0xc0caf5;
  tokyoNight[17] = 0x1a1b26;
  Reported none;
  none.fill(-1);
  for (const auto& reported : { tokyoNight, none })
  {
    const auto surfaces = ChooseSurfaces(reported);
    for (int role = 1; role < RoleCount; ++role)
    {
      const auto r = Resolve(Role(role), surfaces);
      assert(r.fg >= -1 && r.fg <= 15 && r.bg >= -1 && r.bg <= 15);
    }
  }
  std::puts("PASS every role resolves to a palette index");
}

// Every colour role resolves to a terminal palette entry (a palette index 0-255 or the default -1),
// never to RGB, whatever surfaces the terminal's reported theme chooses. With Ghostty's generated
// grey ramp, the surfaces are ramp steps: Box the quietest that shows, Raised the next step.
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
  tokyoNight[ReportedFg] = 0xc0caf5;
  tokyoNight[ReportedBg] = 0x1a1b26;
  // Ghostty 1.3.1's palette-generate ramp for Tokyo Night.
  Reported generated = tokyoNight;
  const int ramp[24] = { 0x1f212d, 0x252734, 0x2b2d3b, 0x313342, 0x37394a, 0x3d4052, 0x434659, 0x494d61,
                         0x505469, 0x565a71, 0x5d6179, 0x636882, 0x6a6f8a, 0x717792, 0x787e9b, 0x7f85a4,
                         0x868cac, 0x8d94b5, 0x949bbe, 0x9ba3c7, 0xa2abd0, 0xaab2d9, 0xb1bae2, 0xb9c2ec };
  for (int i = 0; i < 24; ++i)
    generated[232 + i] = ramp[i];
  Reported none;
  none.fill(-1);
  for (const auto& reported : { tokyoNight, generated, none })
  {
    const auto surfaces = ChooseSurfaces(reported);
    for (int role = 1; role < RoleCount; ++role)
    {
      const auto r = Resolve(Role(role), surfaces);
      assert(r.fg >= -1 && r.fg <= 255 && r.bg >= -1 && r.bg <= 255);
    }
  }
  const auto surfaces = ChooseSurfaces(generated);
  assert(surfaces.box == 232 && surfaces.raised == 233);
  std::puts("PASS every role resolves to a palette index; a generated ramp gives the surfaces");
}

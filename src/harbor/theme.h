#pragma once
// Harbor's colour roles. Every role names terminal palette entries only, never RGB: the
// theme's sixteen ANSI colours (0-15) and its default foreground and background (Default).
// Changing the terminal's theme therefore recolours Harbor with no Harbor setting.
//
// Two neutral surfaces, Box (a message, dialog or composer) and Raised (your own message), stand
// for whichever ANSI index the theme makes a quiet fill behind its foreground.
// ChooseSurfaces picks them from the palette the terminal reports; a terminal that reports
// none draws them on the default background.
//
// A new role is one enum entry before RoleCount and one Specs line.
#include <algorithm>
#include <array>
#include <cmath>

namespace HarborTheme
{
enum Role
{
  Base = 1,
  Muted,
  Accent,
  Received,
  Sent,
  Sender,
  Metadata,
  Selected,
  Surface,
  Good,
  Warning,
  SenderOut,
  MetadataOut,
  CodeIn,
  CodeOut,
  CodeSelected,
  LinkIn,
  LinkOut,
  LinkSelected,
  EmphasisSelected,
  Dialog,
  DialogBorder,
  Backdrop,
  DialogMuted,
  SelectedMuted,
  NoticeBar,
  QuoteShade,
  CodePlain,
  LinkPlain,
  Title,
  TitleUnfocused,
  Button,
  ButtonOlder,
  ButtonFocused,
  ButtonPressed,
  ButtonEnd,
  ButtonOlderEnd,
  ButtonFocusedEnd,
  ButtonPressedEnd,
  RoleCount
};
enum Ink : short
{
  Default = -1,
  Black, Red, Green, Yellow, Blue, Magenta, Cyan, White,
  BrightBlack, BrightRed, BrightGreen, BrightYellow, BrightBlue, BrightMagenta, BrightCyan, BrightWhite,
  Box = 100,
  Raised
};
enum Attr
{
  Plain = 0,
  Dim = 1,     // the terminal blends the foreground toward the background
  Reverse = 2, // foreground and background swap
};
struct Spec
{
  Ink fg, bg;
  int attr;
};
constexpr std::array<Spec, RoleCount> Specs = { {
  { Default, Default, Plain },     // (pair 0 is ncurses' own)
  { Default, Default, Plain },     // Base: body text
  { Default, Default, Dim },       // Muted: secondary text, status line
  { Blue, Default, Plain },        // Accent
  { Default, Box, Plain },         // Received: message box
  { Default, Raised, Plain },      // Sent: your own message box
  { Blue, Box, Plain },            // Sender: name on a message box
  { Default, Box, Dim },           // Metadata: time and marks on a message box
  { Default, Default, Reverse },   // Selected
  { Default, Box, Plain },         // Surface: composer and attachment labels
  { Green, Default, Plain },       // Good
  { Yellow, Default, Plain },      // Warning
  { Green, Raised, Plain },        // SenderOut
  { Default, Raised, Dim },        // MetadataOut
  { Green, Box, Plain },           // CodeIn
  { Green, Raised, Plain },        // CodeOut
  { Default, Default, Reverse },   // CodeSelected
  { Blue, Box, Plain },            // LinkIn
  { Blue, Raised, Plain },         // LinkOut
  { Default, Default, Reverse },   // LinkSelected
  { Default, Default, Reverse },   // EmphasisSelected
  { Default, Box, Plain },         // Dialog: menus and the picker
  { Blue, Box, Plain },            // DialogBorder
  { Default, Default, Dim },       // Backdrop: the screen behind a dialog
  { Default, Box, Dim },           // DialogMuted
  { Default, Default, Reverse | Dim }, // SelectedMuted
  { Blue, Default, Reverse },      // NoticeBar: accent bar with background-coloured text
  { Default, Default, Dim },       // QuoteShade: cut back to the background inside either box
  { Green, Default, Plain },       // CodePlain
  { Blue, Default, Plain },        // LinkPlain
  { Blue, Default, Plain },        // Title: the pane header while it has the keyboard
  { Default, Default, Dim },       // TitleUnfocused
  { Default, Raised, Plain },      // Button: a Telegram inline button on the newest message that has them
  { Default, Box, Dim },           // ButtonOlder: buttons on older messages, quieter
  { Blue, Default, Reverse },      // ButtonFocused: the button the keyboard is on
  { Blue, Default, Reverse },      // ButtonPressed: pressed, until the bot answers
  { Raised, Default, Plain },      // ButtonEnd: a rounded end, the fill's colour on the background
  { Box, Default, Plain },         // ButtonOlderEnd
  { Blue, Default, Plain },        // ButtonFocusedEnd
  { Blue, Default, Plain },        // ButtonPressedEnd
} };

struct Surfaces
{
  short box = Default, raised = Default;
};
struct Resolved
{
  short fg, bg;
  int attr;
};
// colors is the terminal's colour count; an eight-colour terminal shows bright inks as normal ones.
inline Resolved
Resolve(Role role, const Surfaces& surfaces, int colors = 256)
{
  auto ink = [&](Ink i) -> short {
    short index = i == Box ? surfaces.box : i == Raised ? surfaces.raised : short(i);
    return index >= colors ? short(index - 8) : index;
  };
  const Spec& s = Specs[role];
  return { ink(s.fg), ink(s.bg), s.attr };
}

// What the terminal reported: 0-15 the ANSI colours, 16 its foreground, 17 its background,
// each 0xRRGGBB, or -1 when unreported.
using Reported = std::array<int, 18>;
inline double
Luminance(int rgb)
{
  auto channel = [](int c) {
    const double v = c / 255.0;
    return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * channel(rgb >> 16 & 255) + 0.7152 * channel(rgb >> 8 & 255) + 0.0722 * channel(rgb & 255);
}
inline double
Contrast(int a, int b)
{
  const double x = Luminance(a), y = Luminance(b);
  return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}
// A surface is one of the theme's neutral ANSI colours that is visible against its background,
// not heavier than a quiet fill, and keeps its foreground readable. Box is the quietest; Raised
// is the next quietest that differs from Box, or Box when none does.
inline Surfaces
ChooseSurfaces(const Reported& r, int colors = 256)
{
  Surfaces s;
  const int fg = r[16], bg = r[17];
  if (fg < 0 || bg < 0) return s;
  double boxWeight = 0;
  for (int pass = 0; pass < 2; ++pass)
  {
    short best = Default;
    double bestWeight = 0;
    for (short i : { Black, BrightBlack, White, BrightWhite })
    {
      if (i >= colors || r[i] < 0) continue;
      const double weight = Contrast(r[i], bg);
      if (weight < 1.03 || weight > 2.5 || Contrast(fg, r[i]) < 4.0) continue;
      if (pass == 1 && (i == s.box || Contrast(r[i], r[s.box]) < 1.03 || weight < boxWeight)) continue;
      if (best == Default || weight < bestWeight) best = i, bestWeight = weight;
    }
    if (pass == 0)
    {
      if (best == Default) return s;
      s.box = s.raised = best;
      boxWeight = bestWeight;
    }
    else if (best != Default)
      s.raised = best;
  }
  return s;
}
} // namespace HarborTheme

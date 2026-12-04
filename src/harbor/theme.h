#pragma once
// Harbor's colour roles. Every role names terminal palette entries only, never RGB: the
// theme's sixteen ANSI colours (0-15), its default foreground and background (Default), for
// the surfaces a step of the theme's generated grey ramp (232-255), and for the accent fill one
// of two 6x6x6 cube entries (AccentSteps).
// Changing the terminal's theme therefore recolours Harbor with no Harbor setting.
//
// Three neutral surfaces, Box (a message, dialog or composer), Raised (your own message) and Lifted
// (the selected message), stand for whichever palette index the theme makes a quiet fill behind
// its foreground. AccentFill is a quiet fill tinted toward the theme's blue (a dialog's selected
// row), or Lifted when the palette has none. ChooseSurfaces picks them from the palette the
// terminal reports; a terminal that reports none draws them on the default background.
//
// Three contrast steps are saved appearance settings (Steps; zero here is no step, and Harbor's
// defaults are appearance.h's Look): cards moves Box, Raised and Lifted further from the background along the same palette;
// field gives the composer its own fill that many steps beyond the cards and an outline, the
// theme's bright black, or its blue while the pane has the keyboard; muted draws dim text in the
// generated grey ramp's step that many notches nearer the foreground than the terminal's own dim.
//
// A new role is one enum entry before RoleCount and one Specs line.
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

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
  Selected,  // the selected message's card; also a dialog's input line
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
  SelectedMetadata,
  SelectedSender,
  SelectedSenderOut,
  SelectionMark,
  DialogSelected,
  DialogSelectedMark,
  TextSelected,
  Field,             // the composer: its fill, prompt and draft
  FieldEdge,         // the composer's outline
  FieldEdgeFocused,  // the composer's outline while the pane has the keyboard
  RoleCount
};
enum Ink : short
{
  Default = -1,
  Black, Red, Green, Yellow, Blue, Magenta, Cyan, White,
  BrightBlack, BrightRed, BrightGreen, BrightYellow, BrightBlue, BrightMagenta, BrightCyan, BrightWhite,
  Box = 100,
  Raised,
  Lifted,
  AccentFill,
  FieldFill
};
enum Attr
{
  Plain = 0,
  Dim = 1,     // the terminal blends the foreground toward the background
  Reverse = 2, // foreground and background swap
  Shape = 4,   // the glyph draws part of a fill in its foreground, so a backdrop leaves it undimmed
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
  { Default, Lifted, Plain },      // Selected: the selected message's card, the heavier surface step
  { Default, Box, Plain },         // Surface: composer and attachment labels
  { Green, Default, Plain },       // Good
  { Yellow, Default, Plain },      // Warning
  { Green, Raised, Plain },        // SenderOut
  { Default, Raised, Dim },        // MetadataOut
  { Green, Box, Plain },           // CodeIn
  { Green, Raised, Plain },        // CodeOut
  { Green, Lifted, Plain },        // CodeSelected
  { Blue, Box, Plain },            // LinkIn
  { Blue, Raised, Plain },         // LinkOut
  { Blue, Lifted, Plain },         // LinkSelected
  { Blue, Lifted, Plain },         // EmphasisSelected
  { Default, Box, Plain },         // Dialog: menus and the picker
  { Blue, Box, Plain },            // DialogBorder
  { Default, Box, Dim },           // DialogMuted
  { Default, AccentFill, Dim },    // SelectedMuted: hints on a dialog's selected row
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
  { Raised, Default, Shape },      // ButtonEnd: a rounded end, the fill's colour on the background
  { Box, Default, Shape },         // ButtonOlderEnd
  { Blue, Default, Shape },        // ButtonFocusedEnd
  { Blue, Default, Shape },        // ButtonPressedEnd
  { Default, Lifted, Dim },        // SelectedMetadata: time, quote and marks on the selected card
  { Blue, Lifted, Plain },         // SelectedSender
  { Green, Lifted, Plain },        // SelectedSenderOut
  { Default, Blue, Plain },        // SelectionMark: the accent bar at the selected card's left edge, a blank cell
  { Default, AccentFill, Plain },  // DialogSelected: a dialog's selected row
  { Blue, AccentFill, Plain },     // DialogSelectedMark: its arrow
  { Default, Default, Reverse },   // TextSelected: text selected for copying
  { Default, FieldFill, Plain },   // Field
  { BrightBlack, FieldFill, Shape }, // FieldEdge: eighth-block glyphs, the line in the foreground
  { Blue, FieldFill, Shape },      // FieldEdgeFocused
} };

struct Surfaces
{
  short box = Default, raised = Default, lifted = Default, accent = Default;
  short field = Default; // the composer's fill: Box until the field step is set
  short faint = Default; // dim text's ink, or Default for the terminal's own dim
  bool operator==(const Surfaces& o) const
  {
    return box == o.box && raised == o.raised && lifted == o.lifted && accent == o.accent && field == o.field &&
           faint == o.faint;
  }
};
// The contrast steps (PCL-1807); all zero is the look before them.
struct Steps
{
  int cards = 0, field = 0, muted = 0;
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
    short index = i == Box      ? surfaces.box
                  : i == Raised ? surfaces.raised
                  : i == Lifted ? surfaces.lifted
                  : i == AccentFill ? surfaces.accent
                  : i == FieldFill  ? surfaces.field
                                    : short(i);
    return index >= colors ? short(index - 8) : index;
  };
  const Spec& s = Specs[role];
  // Dim text takes the faint ink when there is one, in place of the terminal's dim.
  if (s.attr & Dim && s.fg == Default && surfaces.faint != Default)
    return { surfaces.faint, ink(s.bg), s.attr & ~Dim };
  return { ink(s.fg), ink(s.bg), s.attr };
}

// What the terminal reported: 0-255 its palette, 256 its foreground, 257 its background, each
// 0xRRGGBB, or -1 when unreported.
constexpr int ReportedFg = 256, ReportedBg = 257;
using Reported = std::array<int, 258>;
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
// Ghostty with palette-generate builds the grey ramp (232-255) from the theme, running between its
// background and foreground. A ramp identical to xterm's fixed greys was not generated from the theme.
inline bool
GeneratedRamp(const Reported& r)
{
  bool fixed = true;
  for (int i = 0; i < 24; ++i)
  {
    if (r[232 + i] < 0) return false;
    const int grey = 8 + 10 * i;
    fixed = fixed && r[232 + i] == (grey << 16 | grey << 8 | grey);
  }
  return !fixed;
}
// A surface is one of the theme's neutral colours that shows against the background, is no heavier
// than a quiet fill, and keeps the foreground readable. Box is the quietest; Raised is the next
// heavier one that still differs from Box; Lifted the next that clearly differs from Raised, so a
// selected card reads against your own messages. Each falls back to the one before when there is
// none. The generated grey ramp is tried first, so on it Raised is the step after Box; then ANSI
// 0, 8, 7 and 15; with neither, all stay flat.
inline Surfaces
ChooseFrom(const Reported& r, const std::vector<short>& candidates, int colors)
{
  Surfaces s;
  const int fg = r[ReportedFg], bg = r[ReportedBg];
  short previous = Default;
  double previousWeight = 0;
  for (int pass = 0; pass < 3; ++pass)
  {
    const double apart = pass == 2 ? 1.1 : 1.03;
    short best = Default;
    double bestWeight = 0;
    for (short i : candidates)
    {
      if (i >= colors || r[i] < 0) continue;
      const double weight = Contrast(r[i], bg);
      if (weight < 1.03 || weight > 2.5 || Contrast(fg, r[i]) < 4.0) continue;
      if (pass > 0 && (i == previous || Contrast(r[i], r[previous]) < apart || weight < previousWeight)) continue;
      if (best == Default || weight < bestWeight) best = i, bestWeight = weight;
    }
    if (best == Default)
    {
      if (pass == 0) return s;
      best = previous, bestWeight = previousWeight;
    }
    (pass == 0 ? s.box : pass == 1 ? s.raised : s.lifted) = best;
    previous = best, previousWeight = bestWeight;
  }
  s.accent = s.lifted;
  return s;
}
// Ghostty's palette-generate builds the 6x6x6 cube by interpolating between the background, the six
// ANSI colours and the foreground, with the darker of background and foreground at 16. Then 17
// (0,0,1) is a fifth of the way from a dark theme's background to its blue, and 189 (4,4,5) a fifth
// of the way from a light theme's background toward its blue and magenta. The accent fill is the
// quieter of the two that makes a quiet fill keeping the foreground readable.
constexpr std::array<short, 2> AccentSteps = { 17, 189 };
inline short
ChooseAccent(const Reported& r, int colors)
{
  short best = Default;
  double bestWeight = 0;
  for (short i : AccentSteps)
  {
    if (i >= colors || r[i] < 0) continue;
    const double weight = Contrast(r[i], r[ReportedBg]);
    if (weight < 1.1 || weight > 2.5 || Contrast(r[ReportedFg], r[i]) < 4.0) continue;
    if (best == Default || weight < bestWeight) best = i, bestWeight = weight;
  }
  return best;
}
// The candidate that is n steps further from the background than from: each step the next heavier
// one that differs from it, is no heavier than a quiet fill and keeps the foreground readable.
// It stops at the last such step; a flat surface stays flat.
inline short
Further(const Reported& r, const std::vector<short>& candidates, short from, int n, int colors)
{
  const int fg = r[ReportedFg], bg = r[ReportedBg];
  for (; n > 0 && from != Default; --n)
  {
    short best = Default;
    double bestWeight = 0;
    for (short i : candidates)
    {
      if (i >= colors || r[i] < 0) continue;
      const double weight = Contrast(r[i], bg);
      if (weight <= Contrast(r[from], bg) || Contrast(r[i], r[from]) < 1.03 || weight > 2.5 || Contrast(fg, r[i]) < 4.0)
        continue;
      if (best == Default || weight < bestWeight) best = i, bestWeight = weight;
    }
    if (best == Default) break;
    from = best;
  }
  return from;
}
// The grey ramp's step nearest a blend of the foreground over the background: the terminal's dim
// is half way, and each notch an eighth nearer the foreground.
inline short
FaintStep(const Reported& r, int notches)
{
  const double f = std::min(0.875, 0.5 + 0.125 * notches);
  const int fg = r[ReportedFg], bg = r[ReportedBg];
  auto channel = [&](int shift) {
    return (bg >> shift & 255) + f * ((fg >> shift & 255) - (bg >> shift & 255));
  };
  short best = Default;
  double bestDistance = 0;
  for (short i = 232; i <= 255; ++i)
  {
    double distance = 0;
    for (int shift : { 16, 8, 0 })
      distance += std::pow((r[i] >> shift & 255) - channel(shift), 2);
    if (best == Default || distance < bestDistance) best = i, bestDistance = distance;
  }
  return best;
}
inline Surfaces
ChooseSurfaces(const Reported& r, int colors = 256, const Steps& steps = {})
{
  if (r[ReportedFg] < 0 || r[ReportedBg] < 0) return {};
  const bool ramp = colors >= 256 && GeneratedRamp(r);
  std::vector<short> candidates = { Black, BrightBlack, White, BrightWhite };
  Surfaces s;
  if (ramp)
  {
    std::vector<short> greys;
    for (short i = 232; i <= 255; ++i)
      greys.push_back(i);
    s = ChooseFrom(r, greys, colors);
    if (s.box != Default)
    {
      candidates = greys;
      const short accent = ChooseAccent(r, colors);
      if (accent != Default) s.accent = accent;
    }
  }
  if (s.box == Default) s = ChooseFrom(r, candidates, colors);
  if (steps.cards > 0)
  {
    const bool accentIsLifted = s.accent == s.lifted;
    // A step that lands the dialogs' fill on the selected row's fill would hide the selection: keep the box.
    const short stepped = Further(r, candidates, s.box, steps.cards, colors);
    if (stepped != s.accent || s.box == s.accent) s.box = stepped;
    s.raised = Further(r, candidates, s.raised, steps.cards, colors);
    s.lifted = Further(r, candidates, s.lifted, steps.cards, colors);
    if (accentIsLifted) s.accent = s.lifted;
  }
  s.field = Further(r, candidates, s.box, steps.field, colors);
  if (ramp && steps.muted > 0) s.faint = FaintStep(r, steps.muted);
  return s;
}
} // namespace HarborTheme

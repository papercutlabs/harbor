#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

// Telegram inline buttons: where each button of a row sits, and how the keyboard moves between them.
// A keyboard is given by its rows' button counts, so this part needs nothing of the protocol or the screen.
namespace HarborButtons
{
struct Span
{
  int x, w;
};
// A row's buttons share the panel's width with one-cell gaps; the last takes what the division leaves.
inline std::vector<Span>
Row(int count, int x, int w)
{
  std::vector<Span> spans;
  if (count <= 0)
    return spans;
  const int each = std::max(1, (w - (count - 1)) / count);
  for (int b = 0; b < count; ++b)
  {
    const int bx = x + b * (each + 1);
    spans.push_back({ bx, b == count - 1 ? std::max(1, x + w - bx) : each });
  }
  return spans;
}
// Ends setting 0 is rounded; a rounded button needs both ends and a cell of label between them.
inline bool
Rounded(int ends, int w)
{
  return ends == 0 && w >= 4;
}
enum Move
{
  Previous,
  Next,
  Up,
  Down
};
struct Place
{
  size_t row = 0, column = 0;
  bool operator==(const Place& o) const { return row == o.row && column == o.column; }
};
inline size_t
LastColumn(const std::vector<size_t>& rows, size_t row)
{
  return rows[row] ? rows[row] - 1 : 0;
}
// The button key lands on the last button, the one Telegram puts nearest the reader.
inline Place
Last(const std::vector<size_t>& rows)
{
  return rows.empty() ? Place{} : Place{ rows.size() - 1, LastColumn(rows, rows.size() - 1) };
}
// Previous and Next run through the rows in reading order and stop at the ends; Up and Down keep the
// column where the other row has one.
inline Place
Step(const std::vector<size_t>& rows, Place p, Move m)
{
  if (rows.empty() || p.row >= rows.size())
    return {};
  if (m == Previous && p.column > 0)
    --p.column;
  else if (m == Previous && p.row > 0)
    p = { p.row - 1, LastColumn(rows, p.row - 1) };
  else if (m == Next && p.column + 1 < rows[p.row])
    ++p.column;
  else if (m == Next && p.row + 1 < rows.size())
    p = { p.row + 1, 0 };
  else if (m == Up && p.row > 0)
    p = { p.row - 1, std::min(p.column, LastColumn(rows, p.row - 1)) };
  else if (m == Down && p.row + 1 < rows.size())
    p = { p.row + 1, std::min(p.column, LastColumn(rows, p.row + 1)) };
  return p;
}
}

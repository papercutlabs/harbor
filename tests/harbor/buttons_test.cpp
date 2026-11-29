#include "buttons.h"
#include <cassert>
#include <iostream>
using namespace HarborButtons;
int main()
{
  // Drawing: a row shares the panel with one-cell gaps and the last button takes the remainder.
  auto two = Row(2, 10, 84);
  assert(two.size() == 2 && two[0].x == 10 && two[0].w == 41 && two[1].x == 52 && two[1].x + two[1].w == 94);
  auto three = Row(3, 10, 84);
  assert(three[0].w == 27 && three[1].x == 38 && three[2].x == 66 && three[2].x + three[2].w == 94);
  assert(Row(0, 10, 84).empty() && Row(5, 0, 3).size() == 5);
  assert(Rounded(0, 4) && !Rounded(0, 3) && !Rounded(1, 40));
  // Keyboard: Doug's step, [Explain more, Next] over [Open the plan, Share, Copy id].
  const std::vector<size_t> rows = { 2, 3 };
  assert((Last(rows) == Place{ 1, 2 }) && (Last({}) == Place{}));
  assert((Step(rows, { 1, 2 }, Up) == Place{ 0, 1 }) && (Step(rows, { 0, 1 }, Down) == Place{ 1, 1 }));
  assert((Step(rows, { 0, 1 }, Next) == Place{ 1, 0 }) && (Step(rows, { 1, 0 }, Previous) == Place{ 0, 1 }));
  assert((Step(rows, { 0, 0 }, Previous) == Place{ 0, 0 }) && (Step(rows, { 1, 2 }, Next) == Place{ 1, 2 }));
  assert((Step(rows, { 0, 0 }, Up) == Place{ 0, 0 }) && (Step(rows, { 9, 0 }, Next) == Place{}));
  std::cout << "PASS button rows share the width, rounded ends need room, the keyboard lands last and moves by row and column\n";
}

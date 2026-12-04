#include "find.h"
#include <cassert>
#include <iostream>
// Find in a chat (PCL-1969), through what find offers Harbor: Enter reaches the next older match.
int main()
{
  HarborFind find;
  find.Open("profile/chat");
  find.query = L"shortlist";
  find.Ask(7);
  assert(find.Answer(7, true, 6, { "m6", "m5", "m4", "m3", "m2", "m1" })); // Telegram's answer, newest first
  assert(find.Count() == L"6 matches");
  assert(find.Older() == "m6" && find.Count() == L"1 of 6");
  assert(find.Older() == "m5" && find.Older() == "m4" && find.Older() == "m3");
  assert(find.Reached() == "m3" && find.Count() == L"4 of 6");
  std::cout << "PASS Enter reaches the next older match, and the count says which\n";
}

#pragma once
// Replace this process with another program. Harbor carries Go's runtime, which sends itself SIGURG to pause its
// threads. One on its way while the process is replaced makes macOS kill the new program at its first instruction
// (Go issue 41702; Go's own exec waits for them, a direct execv does not). The default action is to ignore SIGURG,
// and setting it also drops one already sent.
#include <csignal>
#include <unistd.h>
inline void HarborReplaceProcess(const char* target, char* const* argv)
{
  signal(SIGURG, SIG_DFL);
  execv(target, argv);
}

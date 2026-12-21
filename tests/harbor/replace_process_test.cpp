// A program that replaces itself must start even while Go's runtime sends SIGURG to its threads (PCL-2124: macOS
// killed the focus effect in 10 of 400 runs of preview_guard). Here the signal never stops, and a plain execv loses
// about half of the programs it starts.
#include "replaceprocess.h"
#include <cassert>
#include <cerrno>
#include <pthread.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
extern char** environ;
static pthread_t other;
int main(int argc, char** argv)
{
  if (argc == 2)
  {
    static char stack[65536];
    pthread_create(&other, nullptr, [](void*) -> void* {
      stack_t alternate{}; alternate.ss_sp = stack; alternate.ss_size = sizeof(stack); sigaltstack(&alternate, nullptr);
      for (;;) pause();
    }, nullptr);
    struct sigaction action{}; // as Go installs it
    action.sa_handler = [](int) {}; action.sa_flags = SA_ONSTACK | SA_RESTART; sigfillset(&action.sa_mask);
    sigaction(SIGURG, &action, nullptr);
    pthread_t sender;
    pthread_create(&sender, nullptr, [](void*) -> void* { for (;;) pthread_kill(other, SIGURG); }, nullptr);
    usleep(500);
    char* const command[] = { argv[1], nullptr };
    HarborReplaceProcess(argv[1], command);
    return 1;
  }
  char program[] = "/usr/bin/true";
  char* const stage[] = { argv[0], program, nullptr };
  for (int run = 0; run < 12; ++run)
  {
    pid_t child; int status = -1;
    assert(posix_spawn(&child, argv[0], nullptr, nullptr, stage, environ) == 0);
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  }
}

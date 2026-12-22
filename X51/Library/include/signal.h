#ifndef X51_SIGNAL_H
#define X51_SIGNAL_H
#include "X51System.h"
#define SIGHUP X51SignalHangUp
#define SIGINT X51SignalInterrupt
#define SIGQUIT X51SignalQuit
#define SIGILL X51SignalIllegalInstruction
#define SIGABRT X51SignalAbort
#define SIGFPE X51SignalArithmetic
#define SIGKILL X51SignalKill
#define SIGSEGV X51SignalBadAddress
#define SIGPIPE X51SignalBrokenPipe
#define SIGTERM X51SignalTerminate
#define SIGCHLD X51SignalChildChanged
#define SIGWINCH X51SignalWindowChanged
typedef void (*sighandler_t)(int);
#define SIG_DFL ((sighandler_t)0)
#define SIG_IGN ((sighandler_t)1)
int signal(int number, sighandler_t handler);
int kill(int process, int number);
const char *strsignal(int number);
#endif

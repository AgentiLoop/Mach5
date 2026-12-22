#ifndef X51_SYS_WAIT_H
#define X51_SYS_WAIT_H
#define WNOHANG 1
#define WIFEXITED(status) (((status) & 0x7F) == 0)
#define WEXITSTATUS(status) ((status) >> 8 & 0xFF)
#define WTERMSIG(status) ((status) & 0x7F)
int wait(int *status);
int waitpid(int process, int *status, int options);
#endif

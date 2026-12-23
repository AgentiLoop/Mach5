// What Unix programs use to have keys one by one, on X51's own terminal settings. Input is never
// changed on the way and output ends lines with \n alone, so the flags for that do nothing; nor
// do VMIN and VTIME: a read waits for one byte (x51Poll waits for a while).
#ifndef X51_TERMIOS_H
#define X51_TERMIOS_H
#include "X51.h"
typedef uint32_t tcflag_t;
typedef uint8_t cc_t;
#define NCCS 20
struct termios { tcflag_t c_iflag, c_oflag, c_cflag, c_lflag; cc_t c_cc[NCCS]; };
#define ICANON X51_TERMINAL_LINES
#define ECHO X51_TERMINAL_ECHO
#define ISIG X51_TERMINAL_SIGNALS
#define IEXTEN 0x100u
#define BRKINT 0x01u
#define ICRNL 0x02u
#define INPCK 0x04u
#define ISTRIP 0x08u
#define IXON 0x10u
#define IGNBRK 0x20u
#define PARMRK 0x40u
#define INLCR 0x80u
#define IGNCR 0x100u
#define OPOST 0x01u
#define CS8 0x30u
#define CSIZE 0x30u
#define PARENB 0x100u
#define VMIN 16
#define VTIME 17
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
int tcgetattr(int descriptor, struct termios *settings);
int tcsetattr(int descriptor, int when, const struct termios *settings);
void cfmakeraw(struct termios *settings);
#endif

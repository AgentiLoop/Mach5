// The Unix way to a terminal's settings (termios.h, sys/ioctl.h).
#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>

#define KNOWN_FLAGS (X51_TERMINAL_LINES | X51_TERMINAL_ECHO | X51_TERMINAL_SIGNALS)

static int unixResult(int status) {
    if (status >= 0) return 0;
    errno = -status;
    return -1;
}

int tcgetattr(int descriptor, struct termios *settings) {
    struct X51TerminalSettings own;
    int status = x51GetTerminalSettings(descriptor, &own);
    if (status < 0) return unixResult(status);
    memset(settings, 0, sizeof *settings);
    settings->c_lflag = own.flags & KNOWN_FLAGS;
    settings->c_cflag = CS8;
    settings->c_oflag = OPOST;
    settings->c_cc[VMIN] = 1;
    return 0;
}

int tcsetattr(int descriptor, int when, const struct termios *settings) {
    struct X51TerminalSettings own;
    int status = x51GetTerminalSettings(descriptor, &own);
    if (status < 0) return unixResult(status);
    own.flags = settings->c_lflag & KNOWN_FLAGS;
    return unixResult(x51SetTerminalSettings(descriptor, &own));
}

void cfmakeraw(struct termios *settings) {
    settings->c_iflag = settings->c_oflag = settings->c_lflag = 0;
    settings->c_cflag = CS8;
    settings->c_cc[VMIN] = 1;
    settings->c_cc[VTIME] = 0;
}

int ioctl(int descriptor, unsigned long request, ...) {
    struct X51TerminalSettings own;
    if (request != TIOCGWINSZ) return unixResult(-X51ErrorInvalid);
    int status = x51GetTerminalSettings(descriptor, &own);
    if (status < 0) return unixResult(status);
    va_list arguments;
    va_start(arguments, request);
    *va_arg(arguments, struct winsize *) = (struct winsize){ (unsigned short)own.rows, (unsigned short)own.columns, 0, 0 };
    va_end(arguments);
    return 0;
}

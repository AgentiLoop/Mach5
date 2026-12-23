#ifndef X51_IOCTL_H
#define X51_IOCTL_H
struct winsize { unsigned short ws_row, ws_col, ws_xpixel, ws_ypixel; };
#define TIOCGWINSZ 1        // the size of a terminal; there is nothing else
int ioctl(int descriptor, unsigned long request, ...);
#endif

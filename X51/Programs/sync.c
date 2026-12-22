// sync: everything written so far goes to the drive now.
#include <unistd.h>

int main(void) { sync(); return 0; }

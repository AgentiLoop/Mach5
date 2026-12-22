// date: the time, as strftime's format after + says.
#include <stdio.h>
#include <time.h>

int main(int count, char **arguments) {
    char text[256];
    time_t now = time(NULL);
    strftime(text, sizeof text, count > 1 && arguments[1][0] == '+' ? arguments[1] + 1 : "%A, %B %d, %Y %H:%M:%S", localtime(&now));
    puts(text);
    return 0;
}

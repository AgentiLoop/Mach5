// env: the environment, or a program run with more in it: env name=value ... program.
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int count, char **arguments) {
    int index = 1;
    for (; index < count && strchr(arguments[index], '='); index++) {
        char *equals = strchr(arguments[index], '=');
        *equals = 0;
        setenv(arguments[index], equals + 1, 1);
    }
    if (index < count) { execvp(arguments[index], arguments + index); perror(arguments[index]); return 127; }
    for (char **variable = environ; variable && *variable; variable++) puts(*variable);
    return 0;
}

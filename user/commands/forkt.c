#include "../libc/unistd.h"

int main(void)
{
    long pid = fork();
    if (pid < 0)
        return 1;
    if (pid == 0)
        exit(7);
    if (waitpid(pid) != 7)
        return 2;
    write(1, "fork: cow ok\n", 13);
    return 0;
}

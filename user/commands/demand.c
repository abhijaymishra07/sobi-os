#include "../libc/unistd.h"

int main(void)
{
    char *p = (char *)sbrk(8192);
    if ((long)p < 0)
        return 1;
    p[0] = 'a';
    p[4096] = 'b';
    if (p[0] != 'a' || p[4096] != 'b')
        return 2;
    write(1, "demand: ok\n", 11);
    return 0;
}

#include "../libc/unistd.h"

int main(void)
{
    char buf[512];
    long n = ps(buf, sizeof(buf));
    if (n > 0)
        write(1, buf, (unsigned long)n);
    return 0;
}

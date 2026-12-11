#include "../libc/unistd.h"

int main(void)
{
    char buf[64];
    long n;
    long fd = open("/disk/note", 0);
    if (fd < 0)
        return 1;
    n = read((int)fd, buf, sizeof(buf));
    close((int)fd);
    if (n > 0)
        write(1, buf, (unsigned long)n);
    return n > 0 ? 0 : 1;
}

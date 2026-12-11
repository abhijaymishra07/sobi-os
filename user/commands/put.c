#include "../libc/unistd.h"

#define O_WRONLY 1
#define O_CREAT  0x40

int main(void)
{
    const char *msg = "hello-disk\n";
    long fd = open("/disk/note", O_CREAT | O_WRONLY);
    if (fd < 0)
        return 1;
    write((int)fd, msg, 11);
    close((int)fd);
    return 0;
}

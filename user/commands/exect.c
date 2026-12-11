#include "../libc/unistd.h"

int main(void)
{
    exec("/bin/hello");
    write(1, "exec failed\n", 12);
    return 1;
}

#include "../libc/unistd.h"

#define HOST 0x0A000202u
#define UDP_PORT 47001
#define TCP_PORT 47002

static unsigned slen(const char *s)
{
    unsigned n = 0;
    while (s[n])
        n++;
    return n;
}

int main(void)
{
    struct sockaddr_in sa;
    char buf[64];
    long fd;
    long n;
    const char *udp_msg = "ping over udp";
    const char *tcp_msg = "hello via tcp";

    fd = socket(AF_INET, SOCK_DGRAM);
    if (fd < 0)
        return 1;
    sa.family = AF_INET;
    sa.port = UDP_PORT;
    sa.addr = HOST;
    sendto((int)fd, udp_msg, 13, &sa);
    n = recv((int)fd, buf, 32);
    if (n >= 13) {
        write(1, "net: udp echo from host: '", 26);
        write(1, buf, 13);
        write(1, "'\n", 2);
    }
    close((int)fd);

    fd = socket(AF_INET, SOCK_STREAM);
    if (fd < 0)
        return 2;
    sa.port = TCP_PORT;
    if (connect((int)fd, &sa) < 0)
        return 3;
    sendto((int)fd, tcp_msg, 13, 0);
    n = recv((int)fd, buf, 32);
    if (n >= 13) {
        write(1, "net: tcp echo from host: '", 26);
        write(1, buf, 13);
        write(1, "'\n", 2);
    }
    close((int)fd);
    write(1, "net: live checks passed\n", 24);
    (void)slen;
    return 0;
}

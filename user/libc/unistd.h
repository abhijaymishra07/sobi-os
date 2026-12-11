#ifndef USER_UNISTD_H
#define USER_UNISTD_H

long write(int fd, const void *buf, unsigned long n);
long read(int fd, void *buf, unsigned long n);
void exit(int status);
long spawn(const char *path);
long waitpid(long pid);
long getpid(void);
long yield(void);
long uptime(void);
long sleep_ms(unsigned long ms);
long sbrk(long inc);
long fork(void);
long exec(const char *path);
long ps(void *buf, unsigned long n);
long dup2(int oldfd, int newfd);
long mkdir(const char *path);
long unlink(const char *path);
long socket(int family, int type);
long bind(int fd, const void *addr);
long connect(int fd, const void *addr);
long sendto(int fd, const void *buf, unsigned long n, const void *addr);
long recv(int fd, void *buf, unsigned long n);

struct dirent {
    char name[100];
    unsigned int ino;
    unsigned int mode;
};
#define S_IFDIR 0x4000u

#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR   2
#define O_CREAT  0x40
#define O_DIRECTORY 0x10000

#define AF_INET 2
#define SOCK_STREAM 1
#define SOCK_DGRAM 2

struct sockaddr_in {
    unsigned short family;
    unsigned short port;
    unsigned int addr;
};

long open(const char *path, int flags);
long close(int fd);
long readdir(int fd, struct dirent *ent);
long pipeline(const char *a, const char *b);

#endif

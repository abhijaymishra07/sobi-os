#include "libc/unistd.h"

static int slen(const char *s)
{
    int n = 0;
    while (s[n])
        n++;
    return n;
}

static int starts(const char *s, const char *p)
{
    while (*p) {
        if (*s != *p)
            return 0;
        s++;
        p++;
    }
    return 1;
}

static void to_path(char *path, const char *word)
{
    const char *prefix = "/bin/";
    int n = 0;
    while (prefix[n]) {
        path[n] = prefix[n];
        n++;
    }
    for (int i = 0; word[i] && word[i] != ' ' && i < 40; i++)
        path[n++] = word[i];
    path[n] = 0;
}

static char *skip_sp(char *s)
{
    while (*s == ' ')
        s++;
    return s;
}

static void strip_redir(char *line, char **inpath, char **outpath)
{
    char *p = line;
    *inpath = 0;
    *outpath = 0;
    while (*p) {
        if (*p == '>' || *p == '<') {
            int out = *p == '>';
            *p = 0;
            p = skip_sp(p + 1);
            if (out)
                *outpath = p;
            else
                *inpath = p;
            while (*p && *p != ' ')
                p++;
            if (*p) {
                *p = 0;
                p++;
            }
            continue;
        }
        p++;
    }
}

static int run_pipeline(char *line)
{
    char *bar = line;
    while (*bar && *bar != '|')
        bar++;
    if (!*bar)
        return 0;
    *bar = 0;
    char *right = skip_sp(bar + 1);
    char a[64];
    char b[64];
    to_path(a, skip_sp(line));
    to_path(b, right);
    if (pipeline(a, b) < 0)
        write(1, "not found\n", 10);
    return 1;
}

static void apply_redir(const char *inpath, const char *outpath)
{
    if (outpath) {
        long fd = open(outpath, O_CREAT | O_WRONLY);
        if (fd >= 0) {
            dup2((int)fd, 1);
            close((int)fd);
        }
    }
    if (inpath) {
        long fd = open(inpath, O_RDONLY);
        if (fd >= 0) {
            dup2((int)fd, 0);
            close((int)fd);
        }
    }
}

static void drop_redir(const char *inpath, const char *outpath)
{
    if (outpath)
        close(1);
    if (inpath)
        close(0);
}

static void run_line(char *line)
{
    char *inpath;
    char *outpath;
    while (*line == ' ')
        line++;
    if (!*line)
        return;
    if (run_pipeline(line))
        return;
    strip_redir(line, &inpath, &outpath);
    line = skip_sp(line);
    if (starts(line, "exit") && (line[4] == 0 || line[4] == ' '))
        exit(0);
    if (starts(line, "help")) {
        const char *h =
            "built-ins: help echo pwd uptime clear mkdir rm ps exit\n"
            "programs:  ls cat upper hello spin nc (from /bin)\n"
            "redir:     echo hi > /disk/note   cat < /disk/note\n"
            "pipes:     cat | upper\n";
        write(1, h, (unsigned long)slen(h));
        return;
    }
    if (starts(line, "clear")) {
        write(1, "\033[2J\033[H", 7);
        return;
    }
    if (starts(line, "uptime")) {
        char buf[32];
        int n = 0;
        unsigned long ms = (unsigned long)uptime();
        unsigned long s = ms / 1000;
        char digits[20];
        int d = 0;
        do {
            digits[d++] = (char)('0' + s % 10);
            s /= 10;
        } while (s);
        while (d)
            buf[n++] = digits[--d];
        buf[n++] = '.';
        buf[n++] = (char)('0' + (ms % 1000) / 100);
        buf[n++] = 's';
        buf[n++] = '\n';
        write(1, "up ", 3);
        write(1, buf, (unsigned long)n);
        return;
    }
    if (starts(line, "pwd")) {
        write(1, "/\n", 2);
        return;
    }
    if (starts(line, "mkdir ")) {
        mkdir(skip_sp(line + 6));
        return;
    }
    if (starts(line, "rm ")) {
        unlink(skip_sp(line + 3));
        return;
    }
    if (starts(line, "ps") && (line[2] == 0 || line[2] == ' ')) {
        char buf[512];
        long n = ps(buf, sizeof(buf));
        if (n > 0)
            write(1, buf, (unsigned long)n);
        return;
    }
    if (starts(line, "echo")) {
        const char *rest = skip_sp(line + 4);
        apply_redir(inpath, outpath);
        if (*rest)
            write(1, rest, (unsigned long)slen(rest));
        write(1, "\n", 1);
        drop_redir(inpath, outpath);
        return;
    }
    {
        char path[64];
        to_path(path, line);
        apply_redir(inpath, outpath);
        long pid = spawn(path);
        if (pid < 0)
            write(1, "not found\n", 10);
        else
            waitpid(0);
        drop_redir(inpath, outpath);
    }
}

int main(void)
{
    char line[128];
    int n = 0;
    write(1, "$ ", 2);
    for (;;) {
        char c = 0;
        long r = read(0, &c, 1);
        if (r <= 0) {
            yield();
            continue;
        }
        if (c == '\b' || c == 127) {
            if (n > 0) {
                n--;
                write(1, "\b \b", 3);
            }
            continue;
        }
        if (c == '\r')
            c = '\n';
        if (c != '\n') {
            if (n < 127) {
                line[n++] = c;
                write(1, &c, 1);
            }
            continue;
        }
        write(1, "\n", 1);
        line[n] = 0;
        run_line(line);
        n = 0;
        write(1, "$ ", 2);
    }
}

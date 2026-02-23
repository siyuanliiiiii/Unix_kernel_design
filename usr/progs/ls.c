#include "syscall.h"
#include "string.h"
#include "error.h"

#define STDOUT 1
#define STDERR 2
#define BUFSIZE 256

void main(int argc, char* argv[]) {
    const char* dir = "/";
    if (argc > 1) {
        dir = argv[1];
    }
    
    int fd;
    
    if (strcmp(dir, "/") == 0) {
        fd = _open(-1, "/");
    } else {
        char path[256];
        snprintf(path, sizeof(path), "%s/", dir);
        fd = _open(-1, path);
    }
    
    if (fd < 0) {
        dprintf(STDERR, "ls: cannot open %s\n", dir);
        _exit();
    }

    char buf[BUFSIZE];
    long n;
    while ((n = _read(fd, buf, BUFSIZE - 1)) > 0) {
        buf[n] = '\0';
        dprintf(STDOUT, "%s\n", buf);
    }
    
    _close(fd);
}

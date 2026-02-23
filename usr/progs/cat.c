#include "syscall.h"
#include "string.h"
#include "error.h"

#define STDOUT 1
#define STDERR 2
#define BUFSIZE 4096

void main(int argc, char* argv[]) {
    if (argc < 2) {
        dprintf(STDERR, "cat: missing file argument\n");
        _exit();
    }
    
    // Open the first file argument
    int fd = _open(-1, argv[1]);
    if (fd < 0) {
        dprintf(STDERR, "cat: cannot open %s\n", argv[1]);
        _exit();
    }
    
    // Read and write file contents
    char buf[BUFSIZE];
    long n;
    while ((n = _read(fd, buf, BUFSIZE)) > 0) {
        _write(STDOUT, buf, n);
    }
    
    _close(fd);
}

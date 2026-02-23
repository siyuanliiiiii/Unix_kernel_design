#include "syscall.h"
#include "string.h"
#include "error.h"

#define STDIN 0
#define STDOUT 1
#define STDERR 2
#define BUFSIZE 4096

void main(int argc, char* argv[]) {
    int fd;
    int use_stdin = 0;
    
    if (argc < 2) {
        // No file argument, read from STDIN
        fd = STDIN;
        use_stdin = 1;
    } else {
        fd = _open(-1, argv[1]);
        if (fd < 0) {
            dprintf(STDERR, "wc: cannot open %s\n", argv[1]);
            _exit();
        }
    }
    
    long lines = 0;
    long words = 0;
    long bytes = 0;
    int in_word = 0;
    char buf[BUFSIZE];
    long n;
    
    while ((n = _read(fd, buf, BUFSIZE)) > 0) {
        bytes += n;
        for (long i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n') {
                lines++;
            }
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                if (in_word) {
                    words++;
                    in_word = 0;
                }
            } else {
                in_word = 1;
            }
        }
    }
    
    // Count last word if file doesn't end with whitespace
    if (in_word) {
        words++;
    }
    
    if (!use_stdin) {
        _close(fd);
    }
    
    // Output: lines, words, bytes separated by tabs
    char output[128];
    snprintf(output, sizeof(output), "%ld\t%ld\t%ld\n", lines, words, bytes);
    _write(STDOUT, output, strlen(output));
}

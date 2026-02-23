#include "syscall.h"
#include "string.h"
#include "error.h"

#define STDIN 0
#define STDOUT 1
#define STDERR 2
#define BUFSIZE 4096

void main(int argc, char* argv[]) {
    if (argc < 2) {
        dprintf(STDERR, "xargs: missing command\n");
        _exit();
    }
    
    // Read items from STDIN (separated by spaces or newlines)
    char input[BUFSIZE];
    long n = _read(STDIN, input, BUFSIZE - 1);
    if (n < 0) {
        dprintf(STDERR, "xargs: failed to read from stdin\n");
        _exit();
    }
    input[n] = '\0';
    
    char* args[64];
    int arg_count = argc - 1;
    
    for (int i = 1; i < argc; i++) {
        args[i - 1] = argv[i];
    }
    
    char* p = input;
    while (*p && arg_count < 63) {
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') {
            p++;
        }
        if (*p == '\0') break;
        
        args[arg_count] = p;
        arg_count++;
        
        while (*p != ' ' && *p != '\n' && *p != '\r' && *p != '\t' && *p != '\0') {
            p++;
        }
        if (*p != '\0') {
            *p = '\0';
            p++;
        }
    }
    
    args[arg_count] = NULL;
    
    int cmd_fd = _open(-1, args[0]);
    if (cmd_fd < 0) {
        dprintf(STDERR, "xargs: cannot open %s\n", args[0]);
        _exit();
    }
    
    _exec(cmd_fd, arg_count, args);
    
    _close(cmd_fd);
    _exit();
}

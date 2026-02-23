#include "syscall.h"
#include "string.h"
#include "error.h"

#define STDERR 2

void main(int argc, char* argv[]) {
    if (argc < 2) {
        dprintf(STDERR, "touch: missing file argument\n");
        _exit();
    }
    
    for (int i = 1; i < argc; i++) {
        int result = _fscreate(argv[i]);
        if (result < 0) {
            dprintf(STDERR, "touch: cannot create %s\n", argv[i]);
        }
    }
}

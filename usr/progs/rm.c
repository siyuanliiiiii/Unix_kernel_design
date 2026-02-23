#include "syscall.h"
#include "string.h"
#include "error.h"

#define STDERR 2

void main(int argc, char* argv[]) {
    if (argc < 2) {
        dprintf(STDERR, "rm: missing file argument\n");
        _exit();
    }
    
    for (int i = 1; i < argc; i++) {
        int result = _fsdelete(argv[i]);
        if (result < 0) {
            dprintf(STDERR, "rm: cannot delete %s\n", argv[i]);
        }
    }
}

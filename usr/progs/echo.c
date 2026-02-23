#include "syscall.h"
#include "string.h"

#define STDOUT 1

void main(int argc, char* argv[]) {
    // Skip argv[0] which is the program name
    for (int i = 1; i < argc; i++) {
        if (i > 1) {
            _write(STDOUT, " ", 1);
        }
        _write(STDOUT, argv[i], strlen(argv[i]));
    }
    _write(STDOUT, "\n", 1);
}

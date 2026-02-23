#include "syscall.h"

int main(void);

int main() {
    int tid = _fork();

    if(tid== 0) {
        _print("I am the child!\n");
    }
    else {
        _print("I amd the parent\n");
    }
}
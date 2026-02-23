// test_main.c - User mode and syscall unit tests
//
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//
// This file contains unit tests for user mode functionality and system calls.
// User-space programs run AFTER the kernel is initialized, so they only need
// to include syscall.h and call syscalls - NO kernel initialization needed!

#include "syscall.h"
#include "string.h"

// Standard library
#include <stdint.h>
#include <stddef.h>

// Constants for file descriptors
#define STDIN  0
#define STDOUT 1
#define STDERR 2

/**
 * @brief Test _open syscall
 * 
 * Tests opening a file using the _open syscall from user space.
 */
static void test_open(void) {
    _print("Test: _open syscall...\n");
    
    // Try to open a file at fd 3
    int fd = _open(3, "bin/hello");
    if (fd == 3) {
        _print("  [PASS] _open succeeded, fd = 3\n");
    } else if (fd < 0) {
        _print("  [FAIL] _open failed with error code\n");
    } else {
        _print("  [INFO] _open returned fd = ");
        // Note: would need itoa or similar to print number
        _print(" (unexpected fd)\n");
    }
    
    // Try another file
    fd = _open(4, "bin/test_main");
    if (fd == 4) {
        _print("  [PASS] _open test_main succeeded, fd = 4\n");
    } else {
        _print("  [SKIP] Could not open test_main\n");
    }
}

/**
 * @brief Test _exec syscall
 * 
 * Tests executing a program using the _exec syscall from user space.
 */
static void test_exec(void) {
    _print("Test: _exec syscall...\n");
    
    // First, open the program we want to exec
    int fd = _open(5, "bin/hello");
    if (fd != 5) {
        _print("  [SKIP] Could not open bin/hello for exec test\n");
        return;
    }
    
    _print("  [PASS] Opened bin/hello at fd 5\n");
    _print("  [INFO] Calling _exec(5, 0, NULL)...\n");
    
    // Execute the program (this will replace current process)
    int result = _exec(5, 0, NULL);
    
    // Should not reach here on success
    _print("  [FAIL] _exec returned: ");
    // Would need error printing here
    _print("\n");
}

/**
 * @brief Main entry point for user-space tests
 * 
 * This runs in user mode after the kernel is fully initialized.
 * We can only call syscalls (functions starting with _) - no kernel functions!
 */
void main(void) {
    _print("=== User/Syscall Tests Starting ===\n");
    
    test_open();
    // test_exec();  // Commented out - would replace this process
    
    _print("=== User/Syscall Tests Completed ===\n");
    _exit();
}

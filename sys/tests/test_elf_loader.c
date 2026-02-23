// test_elf_loader.c - ELF loader unit tests
//
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//
// This file contains unit tests for ELF loader functionality:
// - ELF file loading
// - Entry point validation
// - Memory mapping verification

#include "test_elf_loader.h"

// System headers
#include "conf.h"
#include "error.h"
#include "string.h"
#include "heap.h"
#include "console.h"
#include "intr.h"
#include "thread.h"
#include "process.h"
#include "memory.h"
#include "device.h"
#include "cache.h"
#include "ktfs.h"
#include "filesys.h"
#include "uio.h"
#include "elf.h"
#include "misc.h"
#include "dev/rtc.h"
#include "dev/uart.h"
#include "dev/virtio.h"
#include "see.h"

// Constants
#define CMNTNAME "c"
#define CDEVNAME "vioblk"
#define CDEVINST 0

// User virtual address range (from elf.c)
#define USER_START_VMA 0x0C0000000UL
#define USER_END_VMA   0x100000000UL

static void mount_cdrive_for_test(void);

/**
 * @brief Test ELF loader functionality
 * 
 * Tests:
 * 1. Successful elf_load call
 * 2. Entry point in valid user VA range
 * 3. Entry point address contains non-zero content (code loaded)
 */
void test_elf_loader(void) {
    kprintf("\n=== Starting ELF Loader Tests ===\n\n");

    struct uio* hello_uio = NULL;
    void (*entry)(void) = NULL;
    int result;
    const char* hello_paths[] = {"usr/bin/hello", "hello", NULL};

    // Mount filesystem for test
    mount_cdrive_for_test();

    // Test 1: Open hello ELF file
    kprintf("Test 1: Opening hello ELF file...\n");
    result = -ENOENT;
    for (int i = 0; hello_paths[i] != NULL; i++) {
        result = open_file(CMNTNAME, hello_paths[i], &hello_uio);
        if (result == 0) {
            kprintf("  [PASS] Opened file '%s'\n", hello_paths[i]);
            break;
        }
    }

    if (result != 0 || hello_uio == NULL) {
        kprintf("  [FAIL] Failed to open hello file: %s\n", error_name(result));
        kprintf("  [SKIP] Cannot continue ELF loader tests without hello file\n");
        return;
    }

    // Test 2: Call elf_load
    kprintf("\nTest 2: Calling elf_load...\n");
    result = elf_load(hello_uio, &entry);
    
    if (result != 0) {
        kprintf("  [FAIL] elf_load failed: %s\n", error_name(result));
        uio_close(hello_uio);
        return;
    }
    
    if (entry == NULL) {
        kprintf("  [FAIL] elf_load returned NULL entry point\n");
        uio_close(hello_uio);
        return;
    }
    
    kprintf("  [PASS] elf_load succeeded\n");
    kprintf("  [INFO] Entry point: %p\n", entry);

    // Test 3: Check entry point is in valid user VA range
    kprintf("\nTest 3: Validating entry point address range...\n");
    uintptr_t entry_addr = (uintptr_t)entry;
    
    if (entry_addr < USER_START_VMA) {
        kprintf("  [FAIL] Entry point 0x%lx is below USER_START_VMA (0x%lx)\n", 
                entry_addr, USER_START_VMA);
        uio_close(hello_uio);
        return;
    }
    
    if (entry_addr >= USER_END_VMA) {
        kprintf("  [FAIL] Entry point 0x%lx is at or above USER_END_VMA (0x%lx)\n", 
                entry_addr, USER_END_VMA);
        uio_close(hello_uio);
        return;
    }
    
    kprintf("  [PASS] Entry point 0x%lx is in valid range [0x%lx, 0x%lx)\n",
            entry_addr, USER_START_VMA, USER_END_VMA);

    // Test 4: Check entry point address contains non-zero content
    kprintf("\nTest 4: Checking entry point content (code loaded)...\n");
    
    // Read first 16 bytes from entry point
    uint8_t* entry_bytes = (uint8_t*)entry;
    int all_zero = 1;
    
    kprintf("  [INFO] First 16 bytes at entry point:\n");
    kprintf("  [INFO] ");
    for (int i = 0; i < 16; i++) {
        kprintf("%02x ", entry_bytes[i]);
        if (entry_bytes[i] != 0) {
            all_zero = 0;
        }
    }
    kprintf("\n");
    
    if (all_zero) {
        kprintf("  [FAIL] Entry point contains all zeros - code was not loaded!\n");
        kprintf("  [INFO] This indicates elf_load did not properly copy code to memory\n");
        uio_close(hello_uio);
        return;
    }
    
    kprintf("  [PASS] Entry point contains non-zero content (code appears to be loaded)\n");

    // Additional debug: Print first few instructions (if we can interpret them)
    kprintf("\n  [INFO] First 8 bytes interpreted as instructions (for debugging):\n");
    kprintf("  [INFO] Raw bytes: ");
    for (int i = 0; i < 8; i++) {
        kprintf("%02x ", entry_bytes[i]);
    }
    kprintf("\n");
    kprintf("  [INFO] Use 'x/8i %p' in gdb to see disassembly\n", entry);

    // Cleanup
    uio_close(hello_uio);
    hello_uio = NULL;

    kprintf("\n=== ELF Loader Tests Completed ===\n\n");
}

/**
 * @brief Mount C drive for testing
 * 
 * Sets up storage device and mounts KTFS filesystem for test access
 */
static void mount_cdrive_for_test(void) {
    struct storage* hd;
    struct cache* cache;
    int result;

    hd = find_storage(CDEVNAME, CDEVINST);
    if (hd == NULL) {
        kprintf("ERROR: Storage device %s%d not found\n", CDEVNAME, CDEVINST);
        halt_failure();
    }

    result = storage_open(hd);
    if (result != 0) {
        kprintf("ERROR: storage_open failed on %s%d: %s\n", CDEVNAME, CDEVINST, error_name(result));
        halt_failure();
    }

    result = create_cache(hd, &cache);
    if (result != 0) {
        kprintf("ERROR: create_cache(%s%d) failed: %s\n", CDEVNAME, CDEVINST, error_name(result));
        halt_failure();
    }

    result = mount_ktfs(CMNTNAME, cache);
    if (result != 0) {
        kprintf("ERROR: mount_ktfs(%s, cache(%s%d)) failed: %s\n", CMNTNAME, CDEVNAME, CDEVINST,
                error_name(result));
        halt_failure();
    }
}

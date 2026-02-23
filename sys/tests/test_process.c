// test_process.c - Process execution test
//
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA

#include "test_process.h"

#include "conf.h"
#include "error.h"
#include "string.h"
#include "console.h"
#include "process.h"
#include "filesys.h"
#include "uio.h"
#include "cache.h"  
#include "see.h"
#include "device.h"

#define CDEVNAME "vioblk"
#define CDEVINST 0
#define CMNTNAME "c"

void mount_cdrive(void) {
    kprintf("Mounting C drive...\n");
    
    struct storage* hd = find_storage(CDEVNAME, CDEVINST);
    if (!hd) {
        kprintf("ERROR: Storage device %s%d not found\n", CDEVNAME, CDEVINST);
        halt_failure();
    }
    kprintf("Found storage device %s%d\n", CDEVNAME, CDEVINST);

    int r = storage_open(hd);
    if (r != 0) {
        kprintf("ERROR: storage_open failed: %s\n", error_name(r));
        halt_failure();
    }
    kprintf("Storage device opened successfully\n");

    struct cache* cache;
    r = create_cache(hd, &cache);
    if (r != 0) {
        kprintf("ERROR: create_cache failed: %s\n", error_name(r));
        halt_failure();
    }

    kprintf("Calling mount_ktfs(%s)...\n", CMNTNAME);
    r = mount_ktfs(CMNTNAME, cache);
    if (r != 0) {
        kprintf("ERROR: mount_ktfs(%s) failed: %s\n", CMNTNAME, error_name(r));
        halt_failure();
    }
}

void test_process(void) {

    mount_cdrive();

    kprintf("Test 1: Execute trek program\n");
    
    struct uio* exefile = NULL;
    int result = open_file(CMNTNAME, "trek", &exefile);
    if(result != 0) {
        kprintf("  [FAIL] Cannot open hello: %s\n", error_name(result));
        return;
    }
    result = process_exec(exefile, 0, NULL);
    
   if(result != 0) {
        kprintf("  [FAIL] process_exec failed: %s\n", error_name(result));
        uio_close(exefile);
        return;
    }

}

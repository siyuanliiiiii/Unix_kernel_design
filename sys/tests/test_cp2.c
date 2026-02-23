// test_cp2.c - CP2 unit tests (filesystem, storage, cache)
//
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//
// This file contains unit tests for CP2 functionality:
// - KTFS filesystem operations
// - VIOBLK storage device
// - Block cache

#include "test_cp2.h"

// System headers
#include "conf.h"
#include "error.h"
#include "string.h"
#include "heap.h"


// Console and interrupts
#include "console.h"
#include "intr.h"

// Thread and process management
#include "thread.h"
#include "process.h"
#include "memory.h"

// Device and storage
#include "device.h"
#include "cache.h"
#include "ktfs.h"
#include "dev/rtc.h"
#include "dev/uart.h"
#include "dev/virtio.h"

// Filesystem
#include "filesys.h"
#include "uio.h"

#include "see.h"

// Constants
#define CMNTNAME "c"
#define CDEVNAME "vioblk"
#define CDEVINST 0

static void test_ktfs(void);
static void test_vioblk(void);
static void test_cache(void);

void test_cp2(void) {
    kprintf("\n=== Starting CP2 Tests ===\n\n");

    test_ktfs();
    // test_vioblk();
    // test_cache();

    kprintf("\n=== CP2 Tests Completed ===\n\n");
}


// void mount_cdrive(void) {
//     kprintf("Mounting C drive...\n");
    
//     struct storage* hd = find_storage(CDEVNAME, CDEVINST);
//     if (!hd) {
//         kprintf("ERROR: Storage device %s%d not found\n", CDEVNAME, CDEVINST);
//         halt_failure();
//     }
//     kprintf("Found storage device %s%d\n", CDEVNAME, CDEVINST);

//     int r = storage_open(hd);
//     if (r != 0) {
//         kprintf("ERROR: storage_open failed: %s\n", error_name(r));
//         halt_failure();
//     }
//     kprintf("Storage device opened successfully\n");

//     struct cache* cache;
//     r = create_cache(hd, &cache);
//     if (r != 0) {
//         kprintf("ERROR: create_cache failed: %s\n", error_name(r));
//         halt_failure();
//     }

//     kprintf("Calling mount_ktfs(%s)...\n", CMNTNAME);
//     r = mount_ktfs(CMNTNAME, cache);
//     if (r != 0) {
//         kprintf("ERROR: mount_ktfs(%s) failed: %s\n", CMNTNAME, error_name(r));
//         halt_failure();
//     }
// }

/**
 * @brief Test KTFS filesystem operations
 * 
 * Tests file creation, opening, error handling, and various edge cases.
 */
static void test_ktfs(void) {
    int rc;
    struct uio* uio = NULL;
    const char* test_file1 = "testfile1";

    struct storage* sto = find_storage(CDEVNAME, CDEVINST);
    storage_open(sto);
    kprintf("sto: %p\n", sto);
    struct cache* cache = NULL;
    create_cache(sto, &cache);
    mount_ktfs(CMNTNAME, cache);

    // Test 1: Create a new file (should succeed)
    kprintf("\nTest 1: Creating new file '%s'...\n", test_file1);
    rc = create_file(CMNTNAME, test_file1);
    if (rc == 0) {
        kprintf("  [PASS] Created file '%s'\n", test_file1);
        
        // Verify file can be opened
        rc = open_file(CMNTNAME, test_file1, &uio);
        if (rc == 0 && uio != NULL) {
            kprintf("  [PASS] File '%s' can be opened\n", test_file1);
            uio_close(uio);
            uio = NULL;
        } else {
            kprintf("  [FAIL] File '%s' cannot be opened after creation: %s\n", test_file1, error_name(rc));
        }
    } else {
        kprintf("  [FAIL] Failed to create file '%s': %s\n", test_file1, error_name(rc));
    }

    // Test 2: Create multiple new files(should succeed)
    const char* testfile2 = "testfile2";
    const char* testfile3 = "testfile3";
    const char* google = "google";
    const char* firefox = "firefox";
    create_file(CMNTNAME, testfile2);

    create_file(CMNTNAME, testfile3);

    create_file(CMNTNAME, google);

    create_file(CMNTNAME, firefox);

    struct uio* io2;
    int rv1 = open_file(CMNTNAME, testfile2, &io2);

    struct uio* io3;
    int rv2 = open_file(CMNTNAME, testfile3, &io3);

    struct uio* io4;
    int rv3 = open_file(CMNTNAME, google, &io4);

    struct uio* io5;
    int rv4 = open_file(CMNTNAME, firefox, &io5);  
    
    if(rv1==0 && rv2 == 0 && rv3 == 0 && rv4 == 0 && io2 && io3 && io4 && io5) {
        kprintf("   [PASS] Pass to create multiple files!\n");
    }
    else {
        kprintf(" [Failed] Fail to create multiple files!\n");
    }

    // Test 3: create duplicate files (should reject)
    int rv5 = create_file(CMNTNAME, testfile3);
    if(rv5 == 0) {
        kprintf("   [Failed] Create duplaite files!\n");
    }
    else {
        kprintf("   [PASS] Did not create duplicate files!\n");
    }

    struct uio* io6;
    int rv6 = open_file(CMNTNAME, testfile2, &io6);
    if(rv6 < 0 || io6 == NULL){
        kprintf("   [FAILED] Failde to open the file");
    }

    // Flush filesystem before cleanup
    fsmgr_flushall();
    
    // Cleanup resources
    if (uio) {
        uio_close(uio);
        uio = NULL;
    }

    if(io2) {
        uio_close(io2);
        io2 = NULL;
    }

    if(io3) {
        uio_close(io3);
        io3 = NULL;
    }

    if(io4) {
        uio_close(io4);
        io4 = NULL;
    }

    if(io5) {
        uio_close(io5);
        io5 = NULL;
    }
    
    kprintf("\n=== KTFS tests completed ===\n\n");
}

/**
 * @brief Test VIOBLK storage device operations
 * 
 * Tests device discovery, block I/O, read/write operations, and error handling.
 */
static void test_vioblk(void) {

    kprintf("\n=== Testing VIOBLK Device ===\n\n");

    struct storage* sto = find_storage(CDEVNAME, CDEVINST);
    kprintf("sto: %p\n", sto);
    kprintf("blksz: %u\n", storage_blksz(sto));

    int rv = storage_open(sto);
    kprintf("rv: %d\n", rv);

    uint8_t* read_buf = kmalloc(512);
    long bytes_read = storage_fetch(sto, 512*12, read_buf, 512);
    kprintf("bytes_read: %ld\n", bytes_read);
    for (int i = 0; i < 512; i++) {
        kprintf("%02x ", read_buf[i]);
    }
    kprintf("\n");

    for(int i = 0; i < 512; i++) {
        read_buf[i] = i;
    }
    long bytes_written = storage_store(sto, 512*12, read_buf, 512);
    kprintf("bytes_written: %ld\n", bytes_written);

    bytes_read = storage_fetch(sto, 512*12, read_buf, 512);
    for (int i = 0; i < 512; i++) {
        kprintf("%02x ", read_buf[i]);
    }
    kprintf("\n");
    kfree(read_buf);
    kprintf("\n=== VIOBLK tests completed ===\n\n");
}
/**
 * @brief Test block cache functionality
 * 
 * Tests cache hits/misses, dirty block handling, eviction, and persistence.
 */
static void test_cache(void) {
    int rc;
    struct storage* sto = NULL;
    struct cache* cache = NULL;
    unsigned int blksz;
    unsigned long long capacity = 0;
    void* blk1 = NULL;
    void* blk2 = NULL;
    uint8_t* verify_buf = NULL;
    uint8_t* backup_buf = NULL;

    kprintf("\n=== Testing Cache with VIOBLK ===\n\n");

    // Test 1: Find and open VIOBLK device
    kprintf("Test 1: Finding and opening VIOBLK device...\n");
    sto = find_storage(CDEVNAME, CDEVINST);
    if (!sto) {
        kprintf("  [FAIL] Could not find VIOBLK device\n");
        return;
    }

    blksz = storage_blksz(sto);
    if (blksz == 0 || (blksz & (blksz - 1)) != 0) {
        kprintf("  [FAIL] Invalid block size: %u\n", blksz);
        return;
    }

    rc = storage_open(sto);
    if (rc == -EBUSY) {
        storage_close(sto);
        rc = storage_open(sto);
    }
    if (rc != 0) {
        kprintf("  [FAIL] storage_open failed: %s\n", error_name(rc));
        return;
    }

    rc = storage_cntl(sto, FCNTL_GETEND, &capacity);
    if (rc != 0 || capacity < blksz) {
        kprintf("  [FAIL] Invalid capacity: %llu\n", capacity);
        storage_close(sto);
        return;
    }
    kprintf("  [PASS] VIOBLK device ready (blksz=%u, capacity=%llu)\n", blksz, capacity);

    // Test 2: Create cache
    kprintf("\nTest 2: Creating cache...\n");
    rc = create_cache(sto, &cache);
    if (rc != 0 || !cache) {
        kprintf("  [FAIL] create_cache failed: %s\n", error_name(rc));
        storage_close(sto);
        return;
    }
    kprintf("  [PASS] Cache created successfully\n");

    // Allocate verification buffer
    verify_buf = kmalloc(blksz);
    backup_buf = kmalloc(blksz);
    if (!verify_buf || !backup_buf) {
        kprintf("  [FAIL] kmalloc failed\n");
        goto cleanup;
    }

    // Test 3: Cache get block (cache miss - first access)
    kprintf("\nTest 3: Cache get block (cache miss)...\n");
    rc = cache_get_block(cache, 0, &blk1);
    if (rc != 0) {
        kprintf("  [FAIL] cache_get_block failed: %s\n", error_name(rc));
        goto cleanup;
    }
    kprintf("  [PASS] Got block 0 from cache\n");
    kprintf("  [INFO] First 16 bytes: ");
    for (unsigned int i = 0; i < 16 && i < blksz; i++) {
        kprintf("%02x ", ((uint8_t*)blk1)[i]);
    }
    kprintf("\n");

    // Backup original data
    memcpy(backup_buf, blk1, blksz);

    // Test 4: Cache release block (clean)
    kprintf("\nTest 4: Cache release block (clean)...\n");
    rc = cache_release_block(cache, blk1, 0);
    if (rc != 0) {
        kprintf("  [FAIL] cache_release_block failed: %s\n", error_name(rc));
        goto cleanup;
    }
    kprintf("  [PASS] Released block as clean\n");

    // Test 5: Cache get block again (cache hit)
    kprintf("\nTest 5: Cache get block again (cache hit)...\n");
    blk1 = NULL;  // Reset pointer
    rc = cache_get_block(cache, 0, &blk1);
    if (rc != 0) {
        kprintf("  [FAIL] cache_get_block failed: %s\n", error_name(rc));
        goto cleanup;
    }
    kprintf("  [PASS] Got block 0 from cache (cache hit)\n");

    // Test 6: Write to block and mark dirty
    kprintf("\nTest 6: Write to block and mark dirty...\n");
    const char* marker = "CACHE_TEST_MARKER";
    const size_t marker_len = strlen(marker);
    const size_t marker_off = 64;
    
    memcpy((uint8_t*)blk1 + marker_off, marker, marker_len);
    rc = cache_release_block(cache, blk1, 1);
    if (rc != 0) {
        kprintf("  [FAIL] cache_release_block(dirty) failed: %s\n", error_name(rc));
        goto cleanup;
    }
    kprintf("  [PASS] Wrote marker and marked block as dirty\n");

    // Test 7: Cache flush
    kprintf("\nTest 7: Cache flush...\n");
    rc = cache_flush(cache);
    if (rc != 0) {
        kprintf("  [FAIL] cache_flush failed: %s\n", error_name(rc));
        goto cleanup;
    }
    kprintf("  [PASS] Cache flushed successfully\n");

    // Test 8: Verify data persisted (read from storage directly)
    kprintf("\nTest 8: Verify data persisted to storage...\n");
    rc = storage_fetch(sto, 0, verify_buf, blksz);
    if (rc != (long)blksz) {
        kprintf("  [FAIL] storage_fetch failed: expected %u, got %ld\n", blksz, rc);
        goto cleanup;
    }
    
    if (memcmp((uint8_t*)verify_buf + marker_off, marker, marker_len) != 0) {
        kprintf("  [FAIL] Data mismatch - marker not found in storage\n");
        goto cleanup;
    }
    kprintf("  [PASS] Data correctly written to storage\n");

    // Restore original data
    memcpy(verify_buf, backup_buf, blksz);
    storage_store(sto, 0, verify_buf, blksz);
    kprintf("  [INFO] Restored original data\n");

    // Test 9: Multiple blocks test
    kprintf("\nTest 9: Multiple blocks test...\n");
    if (capacity >= blksz * 3) {
        // Get block 0
        rc = cache_get_block(cache, 0, &blk1);
        if (rc != 0) {
            kprintf("  [FAIL] Failed to get block 0: %s\n", error_name(rc));
            goto cleanup;
        }
        ((uint8_t*)blk1)[0] = 0xAA;
        rc = cache_release_block(cache, blk1, 1);
        if (rc != 0) {
            kprintf("  [FAIL] Failed to release block 0: %s\n", error_name(rc));
            goto cleanup;
        }

        // Get block 1
        rc = cache_get_block(cache, blksz, &blk2);
        if (rc != 0) {
            kprintf("  [FAIL] Failed to get block 1: %s\n", error_name(rc));
            goto cleanup;
        }
        ((uint8_t*)blk2)[0] = 0xBB;
        rc = cache_release_block(cache, blk2, 1);
        if (rc != 0) {
            kprintf("  [FAIL] Failed to release block 1: %s\n", error_name(rc));
            goto cleanup;
        }

        // Flush both blocks
        rc = cache_flush(cache);
        if (rc != 0) {
            kprintf("  [FAIL] cache_flush failed: %s\n", error_name(rc));
            goto cleanup;
        }

        // Verify both blocks
        rc = storage_fetch(sto, 0, verify_buf, blksz);
        if (rc != (long)blksz || verify_buf[0] != 0xAA) {
            kprintf("  [FAIL] Block 0 verification failed\n");
            goto cleanup;
        }

        rc = storage_fetch(sto, blksz, verify_buf, blksz);
        if (rc != (long)blksz || verify_buf[0] != 0xBB) {
            kprintf("  [FAIL] Block 1 verification failed\n");
            goto cleanup;
        }

        // Restore block 0 from backup - use cache to ensure cache is updated
        blk1 = NULL;
        rc = cache_get_block(cache, 0, &blk1);
        if (rc == 0) {
            memcpy(blk1, backup_buf, blksz);
            cache_release_block(cache, blk1, 1);  // Mark as dirty to write back
            cache_flush(cache);  // Flush to disk
        } else {
            // If block 0 not in cache, write directly
            memcpy(verify_buf, backup_buf, blksz);
            storage_store(sto, 0, verify_buf, blksz);
        }
        
        // Restore block 1 - zero it out
        blk2 = NULL;
        rc = cache_get_block(cache, blksz, &blk2);
        if (rc == 0) {
            memset(blk2, 0, blksz);
            cache_release_block(cache, blk2, 1);  // Mark as dirty
            cache_flush(cache);  // Flush to disk
        } else {
            memset(verify_buf, 0, blksz);
            storage_store(sto, blksz, verify_buf, blksz);
        }

        kprintf("  [PASS] Multiple blocks test passed\n");
    } else {
        kprintf("  [SKIP] Device too small for multiple blocks test\n");
    }

    // Test 10: Cache eviction test (if cache is small enough)
    kprintf("\nTest 10: Cache eviction test...\n");
    if (capacity >= blksz * 100) {  // Need enough space for many blocks
        // Get many blocks to force eviction
        void* blocks[70] = {0};  // More than CACHE_BLK_NUM (64)
        int success_count = 0;
        
        for (int i = 0; i < 70; i++) {
            rc = cache_get_block(cache, (unsigned long long)i * blksz, &blocks[i]);
            if (rc == 0) {
                success_count++;
            } else if (rc == -EBUSY) {
                // Cache full, that's expected
                break;
            } else {
                kprintf("  [FAIL] Unexpected error getting block %d: %s\n", i, error_name(rc));
                goto cleanup_blocks;
            }
        }

        // Release all blocks
        for (int i = 0; i < success_count; i++) {
            if (blocks[i]) {
                cache_release_block(cache, blocks[i], 0);
                blocks[i] = NULL;  // Mark as released to avoid double release
            }
        }

        // Try to get block 0 again (should be evicted, need to fetch from disk)
        rc = cache_get_block(cache, 0, &blk1);
        if (rc != 0) {
            kprintf("  [FAIL] Failed to get block 0 after eviction: %s\n", error_name(rc));
            goto cleanup_blocks;
        }

        // Verify data is correct (should match original)
        if (memcmp(blk1, backup_buf, blksz) != 0) {
            kprintf("  [FAIL] Block 0 data incorrect after eviction\n");
            for(int i = 0; i < 16; i++) {
                kprintf("%02x ", ((uint8_t*)blk1)[i]);
            }
            cache_release_block(cache, blk1, 0);
            goto cleanup_blocks;
        }

        cache_release_block(cache, blk1, 0);
        kprintf("  [PASS] Cache eviction test passed (%d blocks accessed)\n", success_count);

cleanup_blocks:
        // Release any remaining unreleased blocks
        for (int i = 0; i < 70; i++) {
            if (blocks[i]) {
                cache_release_block(cache, blocks[i], 0);
                blocks[i] = NULL;
            }
        }
    } else {
        kprintf("  [SKIP] Device too small for eviction test\n");
    }

    // Test 11: Write-then-read through cache
    kprintf("\nTest 11: Write-then-read through cache...\n");
    if (capacity >= blksz * 2) {
        // Get block 1
        rc = cache_get_block(cache, blksz, &blk2);
        if (rc != 0) {
            kprintf("  [FAIL] Failed to get block 1: %s\n", error_name(rc));
            goto cleanup;
        }

        // Write test pattern
        for (unsigned int i = 0; i < blksz; i++) {
            ((uint8_t*)blk2)[i] = (uint8_t)(0x5A ^ (i & 0xFF));
        }

        rc = cache_release_block(cache, blk2, 1);
        if (rc != 0) {
            kprintf("  [FAIL] Failed to release block 1: %s\n", error_name(rc));
            goto cleanup;
        }

        // Flush
        rc = cache_flush(cache);
        if (rc != 0) {
            kprintf("  [FAIL] cache_flush failed: %s\n", error_name(rc));
            goto cleanup;
        }

        // Get block 1 again (should be cache miss, fetch from disk)
        blk2 = NULL;
        rc = cache_get_block(cache, blksz, &blk2);
        if (rc != 0) {
            kprintf("  [FAIL] Failed to get block 1 again: %s\n", error_name(rc));
            goto cleanup;
        }

        // Verify data
        int data_matches = 1;
        for (unsigned int i = 0; i < blksz; i++) {
            if (((uint8_t*)blk2)[i] != (uint8_t)(0x5A ^ (i & 0xFF))) {
                kprintf("  [FAIL] Data mismatch at offset %u\n", i);
                data_matches = 0;
                break;
            }
        }
        if (!data_matches) {
            cache_release_block(cache, blk2, 0);
            goto cleanup;
        }

        cache_release_block(cache, blk2, 0);
        kprintf("  [PASS] Write-then-read test passed\n");
    } else {
        kprintf("  [SKIP] Device too small for write-then-read test\n");
    }

cleanup:
    if (verify_buf) kfree(verify_buf);
    if (backup_buf) kfree(backup_buf);
    if (sto) storage_close(sto);
    
    kprintf("\n=== Cache tests completed ===\n\n");
}


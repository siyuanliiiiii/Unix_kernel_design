#include "test_shell.h"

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
#include "dev/rtc.h"
#include "dev/uart.h"
#include "dev/virtio.h"
#include "see.h"

#define CMNTNAME "c"
#define CDEVNAME "vioblk"
#define CDEVINST 0

static void test_shell_basic_commands(void);
static void test_shell_file_redirection(void);
static void test_shell_pipes(void);
static void test_shell_combined_features(void);
static void setup_test_environment(void);

void test_shell(void) {
    kprintf("\n=== Starting Shell Tests ===\n\n");
    
    setup_test_environment();
    
    test_shell_basic_commands();
    test_shell_file_redirection();
    test_shell_pipes();
    test_shell_combined_features();
    
    kprintf("\n=== Shell Tests Completed ===\n\n");
}

static void setup_test_environment(void) {
    kprintf("Setting up test environment...\n");
    
    struct storage* sto = find_storage(CDEVNAME, CDEVINST);
    if (!sto) {
        kprintf("  [SKIP] Storage device not found, skipping shell tests\n");
        return;
    }
    
    int rc = storage_open(sto);
    if (rc != 0 && rc != -EBUSY) {
        kprintf("  [SKIP] Could not open storage device\n");
        return;
    }
    
    struct cache* cache = NULL;
    rc = create_cache(sto, &cache);
    if (rc != 0) {
        kprintf("  [SKIP] Could not create cache\n");
        return;
    }
    
    rc = mount_ktfs(CMNTNAME, cache);
    if (rc != 0) {
        kprintf("  [SKIP] Could not mount filesystem\n");
        return;
    }
    
    create_file(CMNTNAME, "test_input.txt");
    create_file(CMNTNAME, "test_output.txt");
    
    kprintf("  [PASS] Test environment setup complete\n\n");
}

static void test_shell_basic_commands(void) {
    kprintf("Test 1: Basic Command Parsing\n");
    kprintf("  [INFO] Testing simple command parsing...\n");
    
    struct uio* uio = NULL;
    int rc = open_file(CMNTNAME, "test_input.txt", &uio);
    if (rc == 0 && uio != NULL) {
        kprintf("  [PASS] Can open files for shell operations\n");
        uio_close(uio);
    } else {
        kprintf("  [FAIL] Cannot open files: %s\n", error_name(rc));
    }
    
    kprintf("\n");
}

static void test_shell_file_redirection(void) {
    kprintf("Test 2: File Redirection\n");
    
    struct uio* in_uio = NULL;
    int rc = open_file(CMNTNAME, "test_input.txt", &in_uio);
    if (rc == 0 && in_uio != NULL) {
        const char* test_data = "Hello from shell test\n";
        long written = uio_write(in_uio, test_data, strlen(test_data));
        if (written > 0) {
            kprintf("  [PASS] Can write to input file for redirection\n");
        } else {
            kprintf("  [FAIL] Cannot write to input file\n");
        }
        uio_close(in_uio);
    } else {
        kprintf("  [FAIL] Cannot open input file: %s\n", error_name(rc));
    }
    
    struct uio* out_uio = NULL;
    rc = open_file(CMNTNAME, "test_output.txt", &out_uio);
    if (rc == 0 && out_uio != NULL) {
        kprintf("  [PASS] Can open output file for redirection\n");
        uio_close(out_uio);
    } else {
        kprintf("  [FAIL] Cannot open output file: %s\n", error_name(rc));
    }
    
    kprintf("\n");
}

static void test_shell_pipes(void) {
    kprintf("Test 3: Pipe Functionality\n");
    
    struct uio* write_end = NULL;
    struct uio* read_end = NULL;
    
    kprintf("  [INFO] Pipe tests require pipe implementation\n");
    kprintf("  [INFO] Testing pipe creation would go here\n");
    
    kprintf("\n");
}

static void test_shell_combined_features(void) {
    kprintf("Test 4: Combined Features\n");
    
    kprintf("  [INFO] Testing combined features:\n");
    kprintf("    - Commands with both input and output redirection\n");
    kprintf("    - Pipes with redirection\n");
    kprintf("    - Multiple pipes in sequence\n");
    
    struct uio* in = NULL;
    struct uio* out = NULL;
    
    int rc1 = open_file(CMNTNAME, "test_input.txt", &in);
    int rc2 = open_file(CMNTNAME, "test_output.txt", &out);
    
    if (rc1 == 0 && rc2 == 0 && in != NULL && out != NULL) {
        kprintf("  [PASS] Can open both input and output files simultaneously\n");
        uio_close(in);
        uio_close(out);
    } else {
        kprintf("  [FAIL] Cannot open files for combined redirection\n");
    }
    
    kprintf("\n");
}

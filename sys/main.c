/*! @file main.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‍‌‌‌​‌‍‌⁠​⁠⁠‌
    @brief main function of the kernel (called from start.s)
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#include "cache.h"
#include "conf.h"
#include "console.h"
#include "dev/ramdisk.h"
#include "dev/rtc.h"
#include "dev/uart.h"
#include "dev/virtio.h"
#include "device.h"
#include "elf.h"
#include "error.h"
#include "filesys.h"
#include "heap.h"
#include "intr.h"
#include "see.h"  // For halt_failure
#include "string.h"
#include "thread.h"
#include "timer.h"
#include "process.h"  // For process_exec

#define INITEXE "shell"

#define CMNTNAME "c"
#define DEVMNTNAME "dev"

// Use ramdisk for testing if USE_RAMDISK is defined (add -DUSE_RAMDISK to CFLAGS)
#ifdef USE_RAMDISK
#define CDEVNAME "ramdisk"
#else
#define CDEVNAME "vioblk"
#endif
#define CDEVINST 0

#ifndef NUART  // number of UARTs
#define NUART 2
#endif

#ifndef NVIODEV  // number of VirtIO devices
#define NVIODEV 8
#endif

static void attach_devices(void);
static void mount_cdrive(void);  // mount primary storage device ("C drive")
static void run_init(void);

void main(void) {
    console_init();
    
    intrmgr_init();

    devmgr_init();
    
    thrmgr_init();
    
    fsmgr_init();
    
    memory_init();
    
    procmgr_init(); 
    
    attach_devices();

    enable_interrupts();

    mount_cdrive();
    
    run_init();

}

void attach_devices(void) {
    int i;
    int result;

    rtc_attach((void*)RTC_MMIO_BASE);
    for (i = 0; i < NUART; i++) attach_uart((void*)UART_MMIO_BASE(i), UART0_INTR_SRCNO + i);

#ifdef USE_RAMDISK
    // Attach ramdisk for testing (no VirtIO needed)
    ramdisk_attach();
#else
    for (i = 0; i < NVIODEV; i++) attach_virtio((void*)VIRTIO_MMIO_BASE(i), VIRTIO0_INTR_SRCNO + i);
#endif

    result = mount_devfs(DEVMNTNAME);

    if (result != 0) {
        kprintf("mount_devfs(%s) failed: %s\n", DEVMNTNAME, error_name(result));
        halt_failure();
    }
}

void mount_cdrive(void) {
    struct storage* hd;
    struct cache* cache;
    int result;

    hd = find_storage(CDEVNAME, CDEVINST);

    if (hd == NULL) {
        kprintf("Storage device %s%d not found\n", CDEVNAME, CDEVINST);
        halt_failure();
    }

    result = storage_open(hd);

    if (result != 0) {
        kprintf("storage_open failed on %s%d: %s\n", CDEVNAME, CDEVINST, error_name(result));
        halt_failure();
    }

    result = create_cache(hd, &cache);

    if (result != 0) {
        kprintf("create_cache(%s%d) failed: %s\n", CDEVNAME, CDEVINST, error_name(result));
        halt_failure();
    }

    result = mount_ktfs(CMNTNAME, cache);

    if (result != 0) {
        kprintf("mount_ktfs(%s, cache(%s%d)) failed: %s\n", CMNTNAME, CDEVNAME, CDEVINST,
                error_name(result));
        halt_failure();
    }
}

void run_init(void) {
    struct uio* shell_uio = NULL;
    int result;
    
    // Try multiple possible paths for shell
    const char* shell_paths[] = {"usr/bin/shell", "shell", "usr/progs/shell", NULL};
    result = -ENOENT;
    
    for (int i = 0; shell_paths[i] != NULL; i++) {
        result = create_file(CMNTNAME, shell_paths[i]);
        if(result < 0) {
            kprintf("Failed to create the file \n");
        }
        result = open_file(CMNTNAME, shell_paths[i], &shell_uio);
        if (result == 0) {
            kprintf("Open file sucess!\b");
            break;
        }
        else {
            kprintf("Failed to open the file!\n");
        }
    }
    
    if (result != 0) {
        kprintf("Failed to open shell: %s\n", error_name(result));
        halt_failure();
    }
    
    // Execute shell
    char* argv[] = {INITEXE, NULL};
    result = process_exec(shell_uio, 1, argv);
    
    if (result != 0) {
        kprintf("process_exec(shell) failed: %s\n", error_name(result));
        uio_close(shell_uio);
        halt_failure();
    }
    
    uio_close(shell_uio);
}

// 全局测试套件 - 运行所有可用的测试
#include "test_memory.h"
#include "test_cp2.h"
#include "test_shell.h"
#include "test_trap.h"
#include "test_fork_preempt.h"
#include "test_pipe.h"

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
#include "process.h"
#include "memory.h"
#include "ktfs.h"
#include "uio.h"

// ---- CP2 Required ----
//#include "syscall.h"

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

#include "./tests/test_process.h"

static void attach_devices(void);
static void mount_cdrive(void);
static void test_elf_loader(void);  // ELF loader 测试函数

void main(void) {
    extern char _kimg_end[];  // provided by kernel.ld
    kprintf("[DEBUG] ===== Kernel main() started =====\n");
    
    kprintf("[DEBUG] Initializing console...\n");
    console_init();
    
    kprintf("[DEBUG] Initializing interrupt manager...\n");
    intrmgr_init();
    
    kprintf("[DEBUG] Initializing device manager...\n");
    devmgr_init();
    
    kprintf("[DEBUG] Initializing thread manager...\n");
    thrmgr_init();
    
    kprintf("[DEBUG] Initializing heap...\n");
    heap_init(_kimg_end, RAM_END);
    
    kprintf("[DEBUG] Initializing filesystem manager...\n");
    fsmgr_init();
    
    kprintf("[DEBUG] Initializing memory manager...\n");
    memory_init();
    
    kprintf("[DEBUG] Initializing process manager...\n");
    procmgr_init();
    
    kprintf("[DEBUG] Attaching devices...\n");
    attach_devices();

    kprintf("[DEBUG] Enabling interrupts...\n");
    enable_interrupts();

    kprintf("[DEBUG] Mounting C drive...\n");
    mount_cdrive();
    
    kprintf("\n");
    kprintf("========================================\n");
    kprintf("开始运行全局测试套件\n");
    kprintf("========================================\n");
    kprintf("\n");
    
    // 运行所有测试
    // 1. Memory 测试（最先运行）
    kprintf("\n[测试 1/7] Memory 测试\n");
    kprintf("----------------------------------------\n");
    test_memory();
    
    // 2. ELF loader 测试
    kprintf("\n[测试 2/7] ELF Loader 测试\n");
    kprintf("----------------------------------------\n");
    test_elf_loader();
    
    // 3. CP2 测试
    kprintf("\n[测试 3/7] CP2 测试\n");
    kprintf("----------------------------------------\n");
    test_cp2();
    
    // 4. Shell 测试
    kprintf("\n[测试 4/7] Shell 测试\n");
    kprintf("----------------------------------------\n");
    test_shell();
    
    // 5. Trap 测试
    kprintf("\n[测试 5/7] Trap 函数测试\n");
    kprintf("----------------------------------------\n");
    run_test_trap();
    
    // 6. Fork 和抢占调度测试
    kprintf("\n[测试 6/7] Fork 和抢占调度测试\n");
    kprintf("----------------------------------------\n");
    run_test_fork_preempt();
    
    // 7. Pipe 测试
    kprintf("\n[测试 7/7] Pipe 测试\n");
    kprintf("----------------------------------------\n");
    run_test_pipe();
    
    kprintf("\n");
    kprintf("========================================\n");
    kprintf("全局测试套件运行完成\n");
    kprintf("========================================\n");
}


static void attach_devices(void) {
    int i;
    int result;
    kprintf("----before rtc attach-----\n");

    rtc_attach((void*)RTC_MMIO_BASE);

    kprintf("---before uart attach-----\n");
    for (i = 0; i < NUART; i++) attach_uart((void*)UART_MMIO_BASE(i), UART0_INTR_SRCNO + i);

    kprintf("------after attach_uart-------\n");
#ifdef USE_RAMDISK
    // Attach ramdisk for testing (no VirtIO needed)
    ramdisk_attach();
#else
    for (i = 0; i < NVIODEV; i++) attach_virtio((void*)VIRTIO_MMIO_BASE(i), VIRTIO0_INTR_SRCNO + i);
    kprintf("------after attach_virtio-------\n");
#endif

    result = mount_devfs(DEVMNTNAME);

    if (result != 0) {
        kprintf("mount_devfs(%s) failed: %s\n", DEVMNTNAME, error_name(result));
        halt_failure();
    }
}

static void mount_cdrive(void) {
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

// ELF loader 测试函数
// 根据测试方案，测试以下内容：
// 1. 打开 hello ELF 文件
// 2. 调用 elf_load
// 3. 检查返回值和 entry 地址
// 4. 验证 entry 地址在用户地址空间范围内
static void test_elf_loader(void) {
    struct uio* hello_uio = NULL;
    void (*entry)(void) = NULL;
    int result;
    
    // 用户地址空间范围（从 elf.c 中定义）
    const unsigned long USER_START_VMA = 0x0C0000000UL;
    const unsigned long USER_END_VMA = 0x100000000UL;
    
    kprintf("========================================\n");
    kprintf("开始 ELF Loader 测试\n");
    kprintf("========================================\n");
    
    // 尝试多个可能的路径来打开 hello 文件
    // mkfs_ktfs 可能存储为 "usr/bin/hello" 或 "hello"
    const char* hello_paths[] = {
        "trek",
        "hello",
        NULL
    };
    
    // 尝试打开文件
    result = -ENOENT;
    for (int i = 0; hello_paths[i] != NULL; i++) {
        kprintf("尝试打开: %s\n", hello_paths[i]);
        result = open_file(CMNTNAME, hello_paths[i], &hello_uio);
        if (result == 0) {
            kprintf("成功打开文件: %s\n", hello_paths[i]);
            break;
        } else {
            kprintf("打开失败 %s: %s\n", hello_paths[i], error_name(result));
        }
    }
    
    if (result != 0) {
        kprintf("错误: 无法打开 hello 文件，所有路径都失败\n");
        kprintf("请确保已使用 mkfs_ktfs 将 hello 打包进文件系统镜像\n");
        kprintf("例如: ./mkfs_ktfs ../../sys/ktfs.raw 8M 16 ../../usr/bin/hello\n");
        return;
    }
    
    // 调用 elf_load
    kprintf("\n调用 elf_load...\n");
    result = elf_load(hello_uio, &entry);
    
    if (result != 0) {
        kprintf("错误: elf_load 失败，返回码: %s\n", error_name(result));
        uio_close(hello_uio);
        return;
    }
    
    kprintf("elf_load 成功！\n");
    
    // 检查 entry 地址
    kprintf("\n检查 entry 地址...\n");
    kprintf("entry = %p (0x%lx)\n", entry, (unsigned long)entry);
    kprintf("USER_START_VMA = 0x%lx\n", USER_START_VMA);
    kprintf("USER_END_VMA = 0x%lx\n", USER_END_VMA);
    
    unsigned long entry_addr = (unsigned long)entry;
    if (entry_addr >= USER_START_VMA && entry_addr < USER_END_VMA) {
        kprintf("✓ entry 地址在用户地址空间范围内 [0x%lx, 0x%lx)\n", 
                USER_START_VMA, USER_END_VMA);
    } else {
        kprintf("✗ 警告: entry 地址不在预期的用户地址空间范围内！\n");
        kprintf("  期望范围: [0x%lx, 0x%lx)\n", USER_START_VMA, USER_END_VMA);
        kprintf("  实际地址: 0x%lx\n", entry_addr);
    }
    
    // 打印用于 gdb 调试的信息
    kprintf("\n用于 GDB 调试的信息:\n");
    kprintf("可以在 GDB 中使用以下命令检查内存:\n");
    kprintf("  x/16bx 0x%lx  (查看 entry 附近的前 16 个字节)\n", entry_addr);
    kprintf("  然后与 objdump -d bin/hello 的输出对比\n");
    
    // 清理
    uio_close(hello_uio);
    
    kprintf("\n========================================\n");
    kprintf("ELF Loader 测试完成\n");
    kprintf("========================================\n");
    
    // 注意：这里不实际执行 entry()，因为：
    // 1. 这需要完整的用户模式支持（CP2/CP3）
    // 2. 当前测试只验证 loader 本身的功能
    // 如果需要实际运行，可以取消下面的注释（需要确保有用户模式支持）
    // kprintf("\n尝试执行 entry...\n");
    // entry();
}

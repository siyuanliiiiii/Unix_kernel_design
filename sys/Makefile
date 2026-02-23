
# Makefile
# 

PREFIX=riscv64-unknown-elf-
QEMU=qemu-system-riscv64

CC=$(PREFIX)gcc
AS=$(PREFIX)as
LD=$(PREFIX)ld
OBJCOPY=$(PREFIX)objcopy
OBJDUMP=$(PREFIX)objdump

OBJS = \
	elf.o \
	see.o \
	uio.o \
	misc.o \
	ktfs.o \
	intr.o \
	excp.o \
	plic.o \
	trap.o \
	start.o \
	heap0.o \
	error.o \
	timer.o \
	cache.o \
	string.o \
	thrasm.o \
	thread.o \
	memory.o \
	syscall.o \
	process.o \
	device.o \
	filesys.o \
	console.o \
	dev/rtc.o \
	dev/uart.o \
	dev/virtio.o \
	dev/viorng.o \
	dev/vioblk.o \
	dev/ramdisk.o \


CFLAGS = -Wall -Werror=implicit-function-declaration
CFLAGS += -fno-omit-frame-pointer -ggdb3 -gdwarf-2
CFLAGS += -mcmodel=medany -fno-pie -no-pie -march=rv64imazicsr -mabi=lp64
CFLAGS += -fno-common -nostdlib -mno-relax -ffreestanding 
CFLAGS += -fno-asynchronous-unwind-tables -mno-riscv-attribute
CFLAGS += -I.

CFLAGS += -DDEBUG #-DTRACE # Everything!
# CFLAGS += -DMEMORY_DEBUG -DMEMORY_TRACE
# CFLAGS += -DHEAP_DEBUG -DHEAP_TRACE
# CFLAGS += -DEZFS_DEBUG -DEZFS_TRACE
# CFLAGS += -DLOCK_DEBUG -DLOCK_TRACE
# CFLAGS += -DPROCESS_DEBUG -DPROCESS_TRACE
# CFLAGS += -DMAIN_DEBUG -DMAIN_TRACE
# CFLAGS += -DSYSCALL_DEBUG -DSYSCALL_TRACE
# CFLAGS += -DUIO_DEBUG -DUIO_TRACE
# CFLAGS += -DTHREAD_DEBUG -DTHREAD_TRACE
# CFLAGS += -DTIMER_DEBUG -DTIMER_TRACE
# CFLAGS += -DVIOGPU_DEBUG -DVIOGPU_TRACE
# CFLAGS += -DCACHE_DEBUG -DCACHE_TRACE
# CFLAGS += -DKTFS_DEBUG -DKTFS_TRACE
# CFLAGS += -DELF_DEBUG -DELF_TRACE

ASFLAGS = -march=rv64imazicsr
LDFLAGS = -melf64lriscv

QEMUOPTS = -global virtio-mmio.force-legacy=false
QEMUOPTS += -machine virt -bios none -nographic

QEMUOPTS += -serial mon:stdio
QEMUOPTS += -serial pty
# Add more UARTs

QEMUOPTS += -object rng-random,filename=/dev/urandom,id=rng0
QEMUOPTS += -device virtio-rng-device,rng=rng0
# Add more RNG devices

QEMUOPTS += -drive file=ktfs.raw,id=blk0,if=none,format=raw,file.locking=off
QEMUOPTS += -device virtio-blk-device,drive=blk0

QEMUOPTS += -monitor pty

###########################################################################

all: kernel.elf

BLOB_OBJCOPY_FLAGS = \
	--add-section .rodata.blob=blob.raw \
	--set-section-flags .rodata.blob=alloc,contents,load,readonly

# Create blob.raw from ktfs.raw for ramdisk testing
# For ramdisk mode, create a smaller filesystem (2M is enough for trek ~136KB)
# Regular mode: create empty blob.raw (not needed when using vioblk)
ifeq ($(USE_RAMDISK),1)
# Create a small ramdisk filesystem with just trek (2M is enough for trek ~107KB)
RAMDISK_FS = ramdisk_ktfs.raw
TREK_PATH = $(shell if [ -f ../usr/games/trek ]; then echo ../usr/games/trek; elif [ -f usr/games/trek ]; then echo usr/games/trek; else echo ""; fi)
MKFS_KTFS = $(shell if [ -f ../util/mkfs_ktfs ]; then echo ../util/mkfs_ktfs; elif [ -f util/mkfs_ktfs ]; then echo util/mkfs_ktfs; else echo ""; fi)

$(RAMDISK_FS):
	@echo "Creating small ramdisk filesystem with trek..."
	@if [ -z "$(MKFS_KTFS)" ] || [ ! -f "$(MKFS_KTFS)" ]; then \
		echo "Error: mkfs_ktfs not found"; exit 1; \
	fi
	@if [ -z "$(TREK_PATH)" ] || [ ! -f "$(TREK_PATH)" ]; then \
		echo "Error: trek file not found at ../usr/games/trek or usr/games/trek"; exit 1; \
	fi
	@$(MKFS_KTFS) $(RAMDISK_FS) 2M 16 $(TREK_PATH)

blob.raw: $(RAMDISK_FS)
	cp $(RAMDISK_FS) blob.raw
else
# Regular mode: create empty blob.raw (ramdisk not used, vioblk used instead)
blob.raw:
	touch blob.raw
endif

blob.o: blob.raw
	echo .end | $(AS) $(ASFLAGS) -o blob.o
	@if [ -f blob.raw ] && [ -s blob.raw ]; then \
		$(OBJCOPY) $(BLOB_OBJCOPY_FLAGS) $@; \
	fi

clean:
	rm -rf *.o dev/*.o tests/*.o demo/*.o *.elf blob.raw ramdisk_ktfs.raw

###################################MAIN.C###################################

# Compile main.o with USE_RAMDISK flag if requested
# Usage: make USE_RAMDISK=1 run
ifeq ($(USE_RAMDISK),1)
CFLAGS += -DUSE_RAMDISK
# When using ramdisk, don't attach virtio-blk device
RAMDISK_QEMUOPTS = -global virtio-mmio.force-legacy=false
RAMDISK_QEMUOPTS += -machine virt -bios none -nographic
RAMDISK_QEMUOPTS += -serial mon:stdio
RAMDISK_QEMUOPTS += -serial pty
RAMDISK_QEMUOPTS += -object rng-random,filename=/dev/urandom,id=rng0
RAMDISK_QEMUOPTS += -device virtio-rng-device,rng=rng0
endif

kernel.elf: $(OBJS) main.o blob.o
	$(LD) $(LDFLAGS) -T kernel.ld -o $@ $^

run: kernel.elf
ifeq ($(USE_RAMDISK),1)
	$(QEMU) $(RAMDISK_QEMUOPTS) -m 8M -kernel $<
else
	$(QEMU) $(QEMUOPTS) -m 8M -kernel $<
endif

debug: kernel.elf
	$(QEMU) $(QEMUOPTS) -m 8M -kernel $<  

################################TEST_MAIN.C#################################

# Add more test objects or test suites
# Note: testsuite_ramdisk, testsuite_viorng, testsuite_elf may not exist
# Only include existing test suites

TEST_OBJS = tests/test_process.o tests/test_cp2.o tests/test_shell.o  

test-kernel.elf: $(TEST_OBJS) tests/test_main.o tests/test_memory.o tests/test_fork_preempt.o tests/test_pipe.o tests/test_trap.o $(OBJS) blob.o
	$(LD) $(LDFLAGS) -T kernel.ld -o $@ $^

run-test: test-kernel.elf
	$(QEMU) $(QEMUOPTS) -m 8M -kernel $<

test: run-test

kill-ktfs:
	@echo "清理占用 ktfs.raw 的进程..." ; \
	pkill -9 qemu-system-riscv64 2>/dev/null || true ; \
	sleep 1 ; \
	if command -v lsof >/dev/null 2>&1; then \
		PIDS=$$(lsof -t ktfs.raw 2>/dev/null || true) ; \
		if [ -n "$$PIDS" ]; then \
			kill -9 $$PIDS 2>/dev/null || true ; \
		fi ; \
	fi ; \
	echo "✅ 清理完成"

debug-test: test-kernel.elf
	$(QEMU) $(QEMUOPTS) -m 8M -kernel $< -S -s

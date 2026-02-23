/*! @file vioblk.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‍‌‌‌​‌‍‌⁠​⁠⁠‌
    @brief VirtIO block device
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#include "devimpl.h"
#ifdef VIOBLK_TRACE
#define TRACE
#endif

#ifdef VIOBLK_DEBUG
#define DEBUG
#endif

#include <limits.h>
#include <stddef.h>

#include "conf.h"
#include "console.h"
#include "device.h"
#include "error.h"
#include "heap.h"
#include "intr.h"
#include "misc.h"
#include "string.h"
#include "thread.h"
#include "uio.h"  // FCNTL
#include "virtio.h"

// COMPILE-TIME PARAMETERS
//

#ifndef VIOBLK_INTR_PRIO
#define VIOBLK_INTR_PRIO 1
#endif

#ifndef VIOBLK_NAME
#define VIOBLK_NAME "vioblk"
#endif

// INTERNAL CONSTANT DEFINITIONS
//

// VirtIO block device feature bits (number, *not* mask)

#define VIRTIO_BLK_F_SIZE_MAX 1
#define VIRTIO_BLK_F_SEG_MAX 2
#define VIRTIO_BLK_F_GEOMETRY 4
#define VIRTIO_BLK_F_RO 5
#define VIRTIO_BLK_F_BLK_SIZE 6
#define VIRTIO_BLK_F_FLUSH 9
#define VIRTIO_BLK_F_TOPOLOGY 10
#define VIRTIO_BLK_F_CONFIG_WCE 11
#define VIRTIO_BLK_F_MQ 12
#define VIRTIO_BLK_F_DISCARD 13
#define VIRTIO_BLK_F_WRITE_ZEROES 14

// VirtIO block request types
#define VIRTIO_BLK_T_IN 0
#define VIRTIO_BLK_T_OUT 1

// VirtIO block status codes
#define VIRTIO_BLK_S_OK 0
#define VIRTIO_BLK_S_IOERR 1
#define VIRTIO_BLK_S_UNSUPP 2

// VirtIO block request header
// CRITICAL: Must be packed to avoid alignment issues
struct virtio_blk_outhdr {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
} __attribute__((packed));

// INTERNAL FUNCTION DECLARATIONS
//

/**
 * @brief Sets the virtq avail and virtq used queues such that they are available for use. (Hint,
 * read virtio.h) Enables the interupt line for the virtio device and sets necessary flags in vioblk
 * device.
 * @param sto Storage IO struct for the storage device
 * @return Return 0 on success or negative error code if error. If the given sto is already opened,
 * then return -EBUSY.
 */
static int vioblk_storage_open(struct storage* sto);

/**
 * @brief Resets the virtq avail and virtq used queues and sets necessary flags in vioblk device. If
 * the given sto is not opened, this function does nothing.
 * @param sto Storage IO struct for the storage device
 * @return None
 */
static void vioblk_storage_close(struct storage* sto);

/**
 * @brief Reads bytecnt number of bytes from the disk and writes them to buf. Achieves this by
 * repeatedly setting the appropriate registers to request a block from the disk, waiting until the
 * data has been populated in block buffer cache, and then writes that data out to buf. Thread
 * sleeps while waiting for the disk to service the request.
 * @param sto Storage IO struct for the storage device
 * @param pos The starting position for the read within the VirtIO device
 * @param buf A pointer to the buffer to fill with the read data
 * @param bytecnt The number of bytes to read from the VirtIO device into the buffer
 * @return The number of bytes read from the device, or negative error code if error
 */
static long vioblk_storage_fetch(struct storage* sto, unsigned long long pos, void* buf,
                                 unsigned long bytecnt);

/**
 * @brief Writes bytecnt number of bytes from the parameter buf to the disk. The size of the virtio
 * device should not change. You should only overwrite existing data. Write should also not create
 * any new files. Achieves this by filling up the block buffer cache and then setting the
 * appropriate registers to request the disk write the contents of the cache to the specified block
 * location. Thread sleeps while waiting for the disk to service the request.
 * @param sto Storage IO struct for the storage device
 * @param pos The starting position for the write within the VirtIO device
 * @param buf A pointer to the buffer with the data to write
 * @param bytecnt The number of bytes to write to the VirtIO device from the buffer
 * @return The number of bytes written to the device, or negative error code if error
 */
static long vioblk_storage_store(struct storage* sto, unsigned long long pos, const void* buf,
                                 unsigned long bytecnt);

/**
 * @brief Given a file io object, a specific command, and possibly some arguments, execute the
 * corresponding functions on the VirtIO block device.
 * @details Any commands such as FCNTL_GETEND should pass back through the arg variable. Do not
 * directly return the value.
 * @details FCNTL_GETEND should return the capacity of the VirtIO block device in bytes.
 * @param sto Storage IO struct for the storage device
 * @param op Operation to execute. vioblk should support FCNTL_GETEND.
 * @param arg Argument specific to the operation being performed
 * @return Status code on the operation performed
 */
static int vioblk_storage_cntl(struct storage* sto, int op, void* arg);

/**
 * @brief The interrupt handler for the VirtIO device. When an interrupt occurs, the system will
 * call this function.
 * @param irqno The interrupt request number for the VirtIO device
 * @param aux A generic pointer for auxiliary data.
 * @return None
 */
static void vioblk_isr(int irqno, void* aux);

// INTERNAL STORAGE INTERFACE
//
static const struct storage_intf vioblk_intf = {
    .blksz = 512,
    .open = &vioblk_storage_open,
    .close = &vioblk_storage_close,
    .fetch = &vioblk_storage_fetch,
    .store = &vioblk_storage_store,
    .cntl = &vioblk_storage_cntl,
};

// INTERNAL TYPE DEFINITIONS
//
struct vioblk_queue {
    struct virtq_desc* desc;  // Allocate dynamically like viorng
    struct virtq_avail* avail;
    struct virtq_used* used;
    uint16_t qlen;
    uint16_t next_free;
    uint16_t last_used;
};

struct vioblk_storage {
    struct storage storage;
    struct storage_intf intf;  // Per-device instance of storage_intf (non-const)
    volatile struct virtio_mmio_regs* regs;
    unsigned int blksz;
    unsigned long long capacity;
    int irqno;
    struct lock lock;
    struct condition cond;
    struct vioblk_queue vq;
    char busy;
    // Persistent buffers for DMA (not on stack) - must be 8-byte aligned for VirtIO spec
    struct virtio_blk_outhdr hdr __attribute__((aligned(8)));
    uint8_t status __attribute__((aligned(8)));
    uint8_t* blkbuf;  // Internal buffer for DMA
};

// EXPORTED FUNCTION DEFINITIONS
//

// Attaches a VirtIO block device. Declared and called directly from virtio.c.
/**
 * @brief Initializes virtio block device with the necessary IO operation functions and sets the
 * required feature bits.
 * @param regs Memory mapped register of Virtio
 * @param irqno Interrupt request number of the device
 * @return None
 */
void vioblk_attach(volatile struct virtio_mmio_regs* regs, int irqno) {
    kprintf("--------------stop in vioblk attach--------------");
    virtio_featset_t enabled_features, wanted_features, needed_features;
    struct vioblk_storage* vbd;
    unsigned int blksz;
    int result;

    trace("%s(regs=%p,irqno=%d)", __func__, regs, irqno);

    assert(regs->device_id == VIRTIO_ID_BLOCK);

    // Signal device that we found a driver

    regs->status |= VIRTIO_STAT_DRIVER;
    __sync_synchronize();  // fence o,io

    // Negotiate features. We need:
    //  - VIRTIO_F_RING_RESET and
    //  - VIRTIO_F_INDIRECT_DESC
    // We want:
    //  - VIRTIO_BLK_F_BLK_SIZE and
    //  - VIRTIO_BLK_F_TOPOLOGY.

    virtio_featset_init(needed_features);
    virtio_featset_init(wanted_features);
    virtio_featset_add(wanted_features, VIRTIO_BLK_F_BLK_SIZE);
    virtio_featset_add(wanted_features, VIRTIO_BLK_F_TOPOLOGY);
    result = virtio_negotiate_features(regs, enabled_features, wanted_features, needed_features);


    if (result != 0) {
        kprintf("%p: virtio feature negotiation failed\n", regs);
        return;
    }
    regs->status |= VIRTIO_STAT_FEATURES_OK;
    __sync_synchronize();

    // If the device provides a block size, use it. Otherwise, use 512.

    if (virtio_featset_test(enabled_features, VIRTIO_BLK_F_BLK_SIZE))
        blksz = regs->config.blk.blk_size;
    else
        blksz = 512;

    // blksz must be a power of two
    assert(((blksz - 1) & blksz) == 0);

    vbd = kcalloc(1, sizeof(*vbd));
    vbd->regs = regs;
    vbd->blksz = blksz;
    vbd->capacity = ((unsigned long long)regs->config.blk.capacity) * blksz;
    vbd->irqno = irqno;
    lock_init(&vbd->lock);
    condition_init(&vbd->cond, "vioblk.cond");

    // Setup virtqueue (similar to viorng)
    regs->queue_sel = 0;
    __sync_synchronize();
    if (regs->queue_ready != 0) {
        kprintf("%p: vioblk queue already in use\n", regs);
        kfree(vbd);
        regs->status |= VIRTIO_STAT_FAILED;
        return;
    }

    uint16_t qmax = regs->queue_num_max;
    if (qmax == 0) {
        kprintf("%p: vioblk queue not available\n", regs);
        kfree(vbd);
        regs->status |= VIRTIO_STAT_FAILED;
        return;
    }

    vbd->vq.qlen = 4;
    if (vbd->vq.qlen > qmax)
        vbd->vq.qlen = qmax;

    // Allocate descriptor array dynamically (like viorng)
    vbd->vq.desc = kcalloc(4, sizeof(struct virtq_desc));  // Need 4 descriptors for block I/O
    vbd->vq.avail = kcalloc(1, VIRTQ_AVAIL_SIZE(vbd->vq.qlen));
    vbd->vq.used = kcalloc(1, VIRTQ_USED_SIZE(vbd->vq.qlen));
    vbd->blkbuf = kcalloc(blksz, 1);  // Allocate internal DMA buffer

    if (!vbd->vq.desc || !vbd->vq.avail || !vbd->vq.used || !vbd->blkbuf) {
        kprintf("%p: vioblk: out of memory for virtqueue\n", regs);
        if (vbd->vq.desc) kfree(vbd->vq.desc);
        if (vbd->vq.avail) kfree(vbd->vq.avail);
        if (vbd->vq.used) kfree(vbd->vq.used);
        if (vbd->blkbuf) kfree(vbd->blkbuf);
        kfree(vbd);
        regs->status |= VIRTIO_STAT_FAILED;
        return;
    }

    vbd->vq.avail->flags = 0;
    vbd->vq.avail->idx = 0;
    vbd->vq.used->idx = 0;
    vbd->vq.used->flags = 0;
    vbd->vq.next_free = 0;
    vbd->vq.last_used = 0;

    virtio_attach_virtq(regs, 0, vbd->vq.qlen, 
                       (uint64_t)(uintptr_t)vbd->vq.desc, 
                       (uint64_t)(uintptr_t)vbd->vq.used, 
                       (uint64_t)(uintptr_t)vbd->vq.avail);

    virtio_enable_virtq(regs, 0);

    kprintf("[vioblk] attached virtq desc=%p avail=%p used=%p qlen=%d\n",
        &vbd->vq.desc, vbd->vq.avail, vbd->vq.used, vbd->vq.qlen);
    kprintf("[vioblk] queue_num_max=%d queue_ready(before)=%d irqno=%d\n",
        regs->queue_num_max, regs->queue_ready, irqno);


    vbd->intf = vioblk_intf;
    vbd->intf.blksz = blksz;
    
    storage_init(&vbd->storage, &vbd->intf, vbd->capacity);
    register_device(VIOBLK_NAME, DEV_STORAGE, &vbd->storage);

    regs->status |= VIRTIO_STAT_DRIVER_OK;
    __sync_synchronize();
}

static int vioblk_storage_open(struct storage* sto) {
    struct vioblk_storage* vbd = (void*)sto - offsetof(struct vioblk_storage, storage);
    lock_acquire(&vbd->lock);
    if (vbd->busy) {
        lock_release(&vbd->lock);
        return -EBUSY;
    }
    vbd->vq.avail->idx = 0;
    vbd->vq.used->idx = 0;
    vbd->vq.avail->flags = 0;
    vbd->vq.used->flags = 0;
    vbd->vq.next_free = 0;
    vbd->vq.last_used = 0;
    vbd->busy = 1;
    vbd->regs->queue_sel = 0;
    __sync_synchronize();
    if (vbd->regs->queue_ready != 1) {
        vbd->busy = 0;
        lock_release(&vbd->lock);
        return -EINVAL;
    }
    
    enable_intr_source(vbd->irqno, VIOBLK_INTR_PRIO, vioblk_isr, vbd);
    if (vbd->regs->interrupt_status) {
        vbd->regs->interrupt_ack = vbd->regs->interrupt_status;
        __sync_synchronize();
    }
    lock_release(&vbd->lock);
    return 0;
}

static void vioblk_storage_close(struct storage* sto) {
    struct vioblk_storage* vbd = (void*)sto - offsetof(struct vioblk_storage, storage);
    lock_acquire(&vbd->lock);
    if (!vbd->busy) {
        lock_release(&vbd->lock);
        return;
    }
    disable_intr_source(vbd->irqno);
    virtio_reset_virtq(vbd->regs, 0);
    __sync_synchronize();
    vbd->busy = 0;
    lock_release(&vbd->lock);
}


static long vioblk_storage_fetch(struct storage* sto, unsigned long long pos, void* buf,
                                 unsigned long bytecnt) {
    if (bytecnt == 0)
        return 0;
    
    struct vioblk_storage* vbd = (void*)sto - offsetof(struct vioblk_storage, storage);
    
    if (pos >= vbd->capacity)
        return 0;
    volatile struct virtio_mmio_regs* regs = vbd->regs;
    if (pos + bytecnt > vbd->capacity)
        bytecnt = vbd->capacity - pos;

    lock_acquire(&vbd->lock);
    vbd->hdr.type = VIRTIO_BLK_T_IN;
    vbd->hdr.reserved = 0;
    vbd->hdr.sector = (uint64_t)(pos / (unsigned long long)vbd->blksz);
    vbd->status = 0xFF;

    uint16_t head = vbd->vq.next_free;
    uint16_t idx1 = (head + 1) % 4;
    uint16_t idx2 = (head + 2) % 4;

    // Setup descriptor chain (kcalloc already zeroed descriptors)
    vbd->vq.desc[head].addr = (uint64_t)(uintptr_t)&vbd->hdr;
    vbd->vq.desc[head].len = sizeof(vbd->hdr);
    vbd->vq.desc[head].flags = VIRTQ_DESC_F_NEXT;
    vbd->vq.desc[head].next = idx1;

    vbd->vq.desc[idx1].addr = (uint64_t)(uintptr_t)vbd->blkbuf;
    vbd->vq.desc[idx1].len = bytecnt;
    vbd->vq.desc[idx1].flags = VIRTQ_DESC_F_WRITE | VIRTQ_DESC_F_NEXT;
    vbd->vq.desc[idx1].next = idx2;

    vbd->vq.desc[idx2].addr = (uint64_t)(uintptr_t)&vbd->status;
    vbd->vq.desc[idx2].len = 1;
    vbd->vq.desc[idx2].flags = VIRTQ_DESC_F_WRITE;
    vbd->vq.desc[idx2].next = 0;

    __sync_synchronize();
    
    vbd->vq.next_free = (idx2 + 1) % 4;
    uint16_t aidx = vbd->vq.avail->idx;
    vbd->vq.avail->ring[aidx % vbd->vq.qlen] = head;
    __sync_synchronize();
    vbd->vq.avail->idx = aidx + 1;
    virtio_notify_avail(regs, 0);
    
    // Wait for completion
    uint16_t old_idx = vbd->vq.last_used;
    while (vbd->vq.used->idx == old_idx) {
        int pie = disable_interrupts();
        if (vbd->vq.used->idx != old_idx) {
            restore_interrupts(pie);
            break;
        }
        condition_wait(&vbd->cond);
        restore_interrupts(pie);
    }
    vbd->vq.last_used++;

    long result = (vbd->status == VIRTIO_BLK_S_OK) ? (long)bytecnt : -EIO;
    if (result > 0) {
        memcpy(buf, vbd->blkbuf, bytecnt);
    }
    lock_release(&vbd->lock);
    return result;
}



//header stuff 
static long vioblk_storage_store(struct storage* sto, unsigned long long pos, const void* buf,
                                 unsigned long bytecnt) {
    if (bytecnt == 0)
        return 0;
    
    struct vioblk_storage* vbd = (void*)sto - offsetof(struct vioblk_storage, storage);
    
    if (pos >= vbd->capacity)
        return 0;
    volatile struct virtio_mmio_regs* regs = vbd->regs;
    if (pos + bytecnt > vbd->capacity)
        bytecnt = vbd->capacity - pos;

    lock_acquire(&vbd->lock);
    memcpy(vbd->blkbuf, buf, bytecnt);
    vbd->hdr.type = VIRTIO_BLK_T_OUT;
    vbd->hdr.reserved = 0;
    vbd->hdr.sector = (uint64_t)(pos / (unsigned long long)vbd->blksz);
    vbd->status = 0xFF;

    uint16_t head = vbd->vq.next_free;
    uint16_t idx1 = (head + 1) % 4;
    uint16_t idx2 = (head + 2) % 4;

    // Setup descriptor chain (kcalloc already zeroed descriptors)
    vbd->vq.desc[head].addr = (uint64_t)(uintptr_t)&vbd->hdr;
    vbd->vq.desc[head].len = sizeof(vbd->hdr);
    vbd->vq.desc[head].flags = VIRTQ_DESC_F_NEXT;
    vbd->vq.desc[head].next = idx1;

    vbd->vq.desc[idx1].addr = (uint64_t)(uintptr_t)vbd->blkbuf;
    vbd->vq.desc[idx1].len = bytecnt;
    vbd->vq.desc[idx1].flags = VIRTQ_DESC_F_NEXT;  
    vbd->vq.desc[idx1].next = idx2;

    vbd->vq.desc[idx2].addr = (uint64_t)(uintptr_t)&vbd->status;
    vbd->vq.desc[idx2].len = 1;
    vbd->vq.desc[idx2].flags = VIRTQ_DESC_F_WRITE;
    vbd->vq.desc[idx2].next = 0;

    __sync_synchronize();
    
    vbd->vq.next_free = (idx2 + 1) % 4;
    uint16_t aidx = vbd->vq.avail->idx;
    vbd->vq.avail->ring[aidx % vbd->vq.qlen] = head;
    __sync_synchronize();
    vbd->vq.avail->idx = aidx + 1;
    virtio_notify_avail(regs, 0);
    
    // Wait for completion
    uint16_t old_idx = vbd->vq.last_used;
    while (vbd->vq.used->idx == old_idx) {
        int pie = disable_interrupts();
        if (vbd->vq.used->idx != old_idx) {
            restore_interrupts(pie);
            break;
        }
        condition_wait(&vbd->cond);
        restore_interrupts(pie);
    }

    vbd->vq.last_used++;

    long result = (vbd->status == VIRTIO_BLK_S_OK) ? (long)bytecnt : -EIO;
    lock_release(&vbd->lock);
    return result;
}

static int vioblk_storage_cntl(struct storage* sto, int op, void* arg) {
    struct vioblk_storage* vbd = (void*)sto - offsetof(struct vioblk_storage, storage);
    switch (op){
    case FCNTL_GETEND:
        *(unsigned long long*)arg = vbd->capacity;
        return 0;
    default:
        return -ENOTSUP;
    }
}

static void vioblk_isr(int irqno, void* aux) {
    struct vioblk_storage* vbd = aux;
    volatile struct virtio_mmio_regs* regs = vbd->regs;
    
    uint32_t isr = regs->interrupt_status;
    if (isr != 0) {
        regs->interrupt_ack = isr;
        __sync_synchronize();
    }
    
    if (vbd->vq.used->idx != vbd->vq.last_used) {
        condition_broadcast(&vbd->cond);
    }
}


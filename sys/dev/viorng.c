// viorng.c - VirtIO rng device
// 
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//

#include "virtio.h"
#include "intr.h"
#include "heap.h"
#include "error.h"
#include "string.h"
#include "thread.h"
#include "devimpl.h"
#include "misc.h"
#include "conf.h"
#include "console.h"

// INTERNAL CONSTANT DEFINITIONS
//

#ifndef VIORNG_BUFSZ
#define VIORNG_BUFSZ 256
#endif

#ifndef VIORNG_NAME
#define VIORNG_NAME "viorng"
#endif

#ifndef VIORNG_IRQ_PRIO
#define VIORNG_IRQ_PRIO 1
#endif

// INTERNAL TYPE DEFINITIONS
//
struct viorng_queue {
    struct virtq_avail* avail;
    struct virtq_desc* desc;
    struct virtq_used* used;
};

/*
* Struct for viorng serial device
*/
struct viorng_serial {
    // FIXME your code goes here
    struct serial base;
    volatile struct virtio_mmio_regs* regs;
    int irqno;
    char opened;

    struct viorng_queue vq;
    uint16_t qlen;
    uint16_t last_used; // the last index we wrote into the descriptor;
    uint8_t buf[VIORNG_BUFSZ]; // staging buffer;

    struct condition done;
};

// INTERNAL FUNCTION DECLARATIONS
//

static int viorng_serial_open(struct serial * ser);

static void viorng_serial_close(struct serial * ser);
static int viorng_serial_recv(struct serial * ser, void * buf, unsigned int bufsz);

static void viorng_isr(int irqno, void * aux);

// INTERNAL GLOBAL VARIABLES
//

static const struct serial_intf viorng_serial_intf = {
    .blksz = 1,
    .open = &viorng_serial_open,
    .close = &viorng_serial_close,
    .recv = &viorng_serial_recv
};

// EXPORTED FUNCTION DEFINITIONS
//

// Attaches a VirtIO rng device. Declared and called directly from virtio.c.
/*
* Attach the viorng serial device to the device table
*/
void viorng_attach(volatile struct virtio_mmio_regs * regs, int irqno) {
    virtio_featset_t enabled_features, wanted_features, needed_features;
    struct viorng_serial * vrng;
    int result;
    
    assert (regs->device_id == VIRTIO_ID_RNG); // assert the MMIO block is a RNG device

    // Signal device that we found a driver

    regs->status |= VIRTIO_STAT_DRIVER;
    // fence o,io
    __sync_synchronize();

    virtio_featset_init(needed_features);
    virtio_featset_init(wanted_features);
    result = virtio_negotiate_features(regs,
        enabled_features, wanted_features, needed_features);

    if (result != 0) {
        kprintf("%p: virtio feature negotiation failed\n", regs);
        return;
    }

    // Allocate and initialize device struct
    // FIXME your code goes here 
    vrng = kcalloc(1, sizeof(struct viorng_serial));
    if(!vrng)
    {
        regs->status |= VIRTIO_STAT_FAILED;
        return;
    }

    vrng->regs = regs;
    vrng->irqno = irqno;
    vrng->opened = 0;
    vrng->last_used = 0;
    condition_init(&vrng->done, "viorng.done");

    // ---- Virtq 0 setup (split ring) -------
    regs->queue_sel = 0;
  
    // fence o,oi
    __sync_synchronize();

    // read queue_ready
    if (regs->queue_ready != 0) {
        kprintf("%p: viorng queue already in use\n", regs);
        regs->status |= VIRTIO_STAT_FAILED;
        return;
    }

    // read queue num max
    uint16_t qmax = regs->queue_num_max;
    if(qmax == 0)
    {
        kprintf("%p: viorng queue not available\n", regs);
        kfree(vrng);
        regs->status |= VIRTIO_STAT_FAILED;
        return;
    }

    vrng->qlen = 1; // hardcode the queue size to be 1 for cp2
    if (vrng->qlen > qmax)
        vrng->qlen = qmax;

    vrng->vq.desc = kcalloc(vrng->qlen, sizeof(struct virtq_desc));
    vrng->vq.avail = kcalloc(1, VIRTQ_AVAIL_SIZE(vrng->qlen));
    vrng->vq.used = kcalloc(1, VIRTQ_USED_SIZE(vrng->qlen));
 
    if (!vrng->vq.desc || !vrng->vq.avail || !vrng->vq.used) {
        kprintf("%p: viorng: out of memory for virtqueue\n", regs);
        // Free any successfully allocated memory
        if (vrng->vq.desc) kfree(vrng->vq.desc);
        if (vrng->vq.avail) kfree(vrng->vq.avail);
        if (vrng->vq.used) kfree(vrng->vq.used);
        kfree(vrng);
        regs->status |= VIRTIO_STAT_FAILED;
        return;
    }

    vrng->vq.avail->flags = 0;
    vrng->vq.avail->idx = 0;
    vrng->vq.used->idx = 0;
    vrng->vq.used->flags = 0;

    virtio_attach_virtq(
        regs, 0, vrng->qlen,
        (uint64_t)(uintptr_t)vrng->vq.desc,
        (uint64_t)(uintptr_t)vrng->vq.used,
        (uint64_t)(uintptr_t)vrng->vq.avail
    );

    virtio_enable_virtq(regs, 0);

    regs->status |= VIRTIO_STAT_DRIVER_OK; //set the driver to OK

    // FIXME your code goes here
    serial_init(&vrng->base, &viorng_serial_intf);
    register_device(VIORNG_NAME, DEV_SERIAL, vrng);
}

/*
* open the viorng serial device by initalizing the descriptors and enabling interrupt
*/
int viorng_serial_open(struct serial * ser) {
    // FIXME your code goes here
    struct viorng_serial* const vrng = 
        (void*)ser - offsetof(struct viorng_serial, base);
    
    if (vrng->opened != 0)
        return -EBUSY;

    vrng->vq.avail->idx = 0;
    vrng->vq.used->idx = 0;
    vrng->last_used = 0;
    vrng->vq.avail->flags = 0;
    vrng->vq.used->flags = 0;

    vrng->regs->queue_sel = 0;
    __sync_synchronize();
    if(vrng->regs->queue_ready != 1)
        return -EINVAL;

    trace("%s()", __func__);   

    enable_intr_source(vrng->irqno, VIORNG_IRQ_PRIO, viorng_isr, vrng);

    // Clear any stale interrupt latch
    if (vrng->regs->interrupt_status) {
        vrng->regs->interrupt_ack = vrng->regs->interrupt_status;
        __sync_synchronize();
    }
    vrng->opened = 1;

    return 0;
}

/*
* Close the viorng serial device by reset the descriptors and disabling the interrupt
*/
void viorng_serial_close(struct serial * ser) {
    // FIXME your code goes here
    if(!ser) return;
    struct viorng_serial * const vrng =
        (void*)ser - offsetof(struct viorng_serial, base);

    if(!vrng->opened) return;
    
    virtio_reset_virtq(vrng->regs, 0);  // Reset queue 0, not irqno
    disable_intr_source(vrng->irqno);
    vrng->opened = 0;
}

/*
* Receive bytes thru viorng serial device by putting data onto the avail ring and notify
* COndition wait until the isr wakes us up
*/
int viorng_serial_recv(struct serial * ser, void * buf, unsigned int bufsz) {
    //FIXME your code goes here
    if (!ser || !buf) return -EINVAL;
    struct viorng_serial * const vrng =
        (void*)ser - offsetof(struct viorng_serial, base);

    if (!vrng->opened)          return -EINVAL;
    if (bufsz == 0)             return 0;

    uint32_t want = bufsz;
    if (want > VIORNG_BUFSZ) want = VIORNG_BUFSZ;

    // build a descriptor
    struct virtq_desc * d = &vrng->vq.desc[0];
    d->addr  = (uint64_t)(uintptr_t)vrng->buf;
    d->len   = want;
    d->flags = VIRTQ_DESC_F_WRITE;
    d->next  = 0;

    // publish to avail ring and notify
    uint16_t aidx = vrng->vq.avail->idx;
    vrng->vq.avail->ring[aidx % vrng->qlen] = 0; 
    __sync_synchronize();                    
    vrng->vq.avail->idx = aidx + 1;

    virtio_notify_avail(vrng->regs, 0);

    // Wait for completion - disable interrupts during check to avoid race with ISR
    // condition_wait can be called with interrupts disabled to avoid race conditions
    while (vrng->vq.used->idx == vrng->last_used) {
        int pie = disable_interrupts();
        // Check again with interrupts disabled to avoid race
        if (vrng->vq.used->idx != vrng->last_used) {
            restore_interrupts(pie);
            break;
        }
        condition_wait(&vrng->done);
        restore_interrupts(pie);
    }

    // Consume used entry
    struct virtq_used_elem * e =
        &vrng->vq.used->ring[vrng->last_used % vrng->qlen];
    vrng->last_used++;

    uint32_t got = e->len;
    if (got > want) got = want;

    memcpy(buf, vrng->buf, got);
    return (int)got;
}

/*
* viorng serial device ISR
* waking up the sleeping threads upon completion
*/
void viorng_isr(int irqno, void * aux) {
    // FIXME your code goes here
    struct viorng_serial * vrng = aux;
    volatile struct virtio_mmio_regs * regs = vrng->regs;

    uint32_t isr = regs->interrupt_status;
    if (isr != 0) {
        regs->interrupt_ack = isr;   
        __sync_synchronize();
    }

    if (vrng->vq.used->idx != vrng->last_used)
        condition_broadcast(&vrng->done);
}



/*! @file uio.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‍‌‌‌​‌‍‌⁠​⁠⁠‌
    @brief Uniform I/O interface
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#ifdef UIO_DEBUG
#define DEBUG
#endif

#ifdef UIO_TRACE
#define TRACE
#endif

#include "uio.h"

#include <stddef.h>  // for NULL and offsetof

#include "error.h"
#include "heap.h"
#include "memory.h"
#include "misc.h"
#include "string.h"
#include "thread.h"
#include "uioimpl.h"

static void nulluio_close(struct uio* uio);

static long nulluio_read(struct uio* uio, void* buf, unsigned long bufsz);

static long nulluio_write(struct uio* uio, const void* buf, unsigned long buflen);

static void pipeuio_close(struct uio* uio);

static long pipeuio_read(struct uio* uio, void* buf, unsigned long bufsz);

static long pipeuio_write(struct uio* uio, const void* buf, unsigned long buflen);

// INTERNAL GLOBAL VARIABLES AND CONSTANTS
//
 
struct pipe {
    void* buffer;//buffer
    size_t head;//read
    size_t tail;//wirte
    size_t len;
    struct lock lock;
    struct condition r_cond;
    struct condition w_cond;
    int w; 
    int r;
};

struct pipeuio{
    struct uio uio;
    struct pipe* pipe;
    int rw; // 0 if read, 1 if write
};


void uio_close(struct uio* uio) {
    debug("uio_close: refcnt=%d, has_close=%d", uio->refcnt, (uio->intf->close != NULL));

    // Decrement reference count if it's greater than 0
    if (uio->refcnt > 0) {
        uio->refcnt--;
        debug("uio_close: decremented refcnt to %d", uio->refcnt);
    }

    // Only call the actual close method when refcnt reaches 0
    if (uio->refcnt == 0 && uio->intf->close != NULL) {
        debug("uio_close: calling close method");
        uio->intf->close(uio);
    } else if (uio->refcnt > 0) {
        debug("uio_close: NOT calling close (refcnt=%d still has references)", uio->refcnt);
    }
}

long uio_read(struct uio* uio, void* buf, unsigned long bufsz) {
    if (uio->intf->read != NULL) {
        if (0 <= (long)bufsz)
            return uio->intf->read(uio, buf, bufsz);
        else
            return -EINVAL;
    } else
        return -ENOTSUP;
}

long uio_write(struct uio* uio, const void* buf, unsigned long buflen) {
    if (uio->intf->write != NULL) {
        if (0 <= (long)buflen)
            return uio->intf->write(uio, buf, buflen);
        else
            return -EINVAL;
    } else
        return -ENOTSUP;
}

int uio_cntl(struct uio* uio, int op, void* arg) {
    if (uio->intf->cntl != NULL)
        return uio->intf->cntl(uio, op, arg);
    else
        return -ENOTSUP;
}

unsigned long uio_refcnt(const struct uio* uio) {
    assert(uio != NULL);
    return uio->refcnt;
}

int uio_addref(struct uio* uio) { return ++uio->refcnt; }

struct uio* create_null_uio(void) {
    static const struct uio_intf nulluio_intf = {
        .close = &nulluio_close, .read = &nulluio_read, .write = &nulluio_write};

    static struct uio nulluio = {.intf = &nulluio_intf, .refcnt = 0};

    return &nulluio;
}

static void nulluio_close(struct uio* uio) {
    // ...
}

static long nulluio_read(struct uio* uio, void* buf, unsigned long bufsz) {
    // ...
    return -ENOTSUP;
}

static long nulluio_write(struct uio* uio, const void* buf, unsigned long buflen) {
    // ...
    return -ENOTSUP;
}


static void pipeuio_close(struct uio* uio){
    struct pipeuio* pipeuio = (struct pipeuio*)uio;
    struct pipe * p = pipeuio->pipe;
    int should_free_pipe = 0;
    lock_acquire(&p->lock);
    if(pipeuio->rw){
        p->w--;
        condition_broadcast(&p->r_cond);
    } else {
        p->r--;
        condition_broadcast(&p->w_cond);
    }
    if(p->w==0 && p->r ==0){
        should_free_pipe = 1;
        free_phys_page(p->buffer);
    }
    lock_release(&p->lock);

    if(should_free_pipe){
        kfree(p);
    }
    kfree(pipeuio);
}

static long pipeuio_read(struct uio* uio, void* buf, unsigned long bufsz){
    struct pipeuio* pipeuio = (struct pipeuio *)uio;
    struct pipe * p = pipeuio->pipe;
    char * dst = (char*) buf;
    if (pipeuio->rw) return -ENOTSUP;
    if (bufsz == 0) return 0;
    size_t cnt = 0;
    while (cnt < bufsz){
        lock_acquire(&p->lock);
        while( p->len == 0){
            if(p->w ==0){
                lock_release(&p->lock);
                return cnt > 0 ? cnt : 0;
            }
            if(cnt > 0){
                lock_release(&p->lock);
                return cnt;
            }
            lock_release(&p->lock);
            condition_wait(&p->r_cond);
            lock_acquire(&p->lock);
        }
        size_t to_read = bufsz - cnt;
        if(to_read > p->len){
            to_read = p->len;
        }
        size_t avail = PAGE_SIZE- p->head;
        if(to_read > avail){
            to_read = avail;
        }
        memcpy(dst + cnt, (char*)p->buffer + p->head, to_read);
        p->head = (p->head + to_read) % PAGE_SIZE;
        p->len -= to_read;
        cnt +=to_read;
        condition_broadcast(&p->w_cond);
        lock_release(&p->lock);
    }
    return cnt;
}

static long pipeuio_write(struct uio* uio, const void* buf, unsigned long buflen){
    struct pipeuio* pipeuio = (struct pipeuio*)uio;
    if(!pipeuio->rw) return -ENOTSUP;
    if(buflen == 0) return 0;

    struct pipe* p = pipeuio->pipe;
    const char* src = (const char*) buf;
    size_t cnt = 0;

    while(cnt < buflen){
        lock_acquire(&p->lock);
        if(p->r ==0){
            lock_release(&p->lock);
            if(cnt > 0){
                return cnt;
            } else {
                return -EPIPE;
            }
        }
        while(p->len == PAGE_SIZE){
            if (p->r==0){
                lock_release(&p->lock);
                if(cnt > 0){
                    return cnt;
                } else {
                    return -EPIPE;
                }
            }
            lock_release(&p->lock);
            condition_wait(&p->w_cond);
            lock_acquire(&p->lock);
        }
        size_t to_write = buflen - cnt;
        size_t avail = PAGE_SIZE - p->len;
        if(to_write > avail){
            to_write = avail;
        }

        size_t space = PAGE_SIZE - p->tail;
        if(to_write > space){
            to_write = space;
        }
        memcpy((char*)p->buffer + p->tail,src+cnt, to_write);
        p->tail = (p->tail + to_write) % PAGE_SIZE;
        p->len += to_write;
        cnt +=to_write;
        condition_broadcast(&p->r_cond);
        lock_release(&p->lock);
    }
    return cnt;

}

/**
 * @brief Creates a unidirectional pipe
 * @details Allocates memory for the pipe struct and initializes all necessary parts for the pipe
 * Allocates memory for the pipe struct and initializes all necessary parts for the pipe
 * You will have to modify the passed in pointers to point to the relevant pipe io interfaces. For
 * example, you will have to create a pipe write interface that will be referenced by the wioptr.
 * For this we also have intentionally chosen to give you freedom with how your pipes implementation
 * works internally. The following are additional details regarding implementation. You should use a
 * simple buffer of PAGE_SIZE that you can allocate using your alloc_phys_page function. We recommend
 * head and tail pointers to keep track of read and write positions. This buffer is the channel in
 * which we write based on the tail and read based on the head. You will also have to use condition
 * variables to have the reader signal the writer and vice versa. This signaling has to be done on
 * updates to the buffer so that the other can properly respond. This signaling is necessary because
 * the reader and writer must sleep while they are waiting for the others actions. You should note
 * that the reader should only be forced to wait if a writer exists, and a writer should only be
 * forced to wait if a reader exists. When closing the reader or writer you should also free the
 * buffer if it is possible (consider why it would not always be possible). This implementation
 * facilitates one-way communication, allowing messages to be sent from one program to another, kind
 * of like a mailbox.
 * @param wptr Double pointer to return write uio struct to caller
 * @param rptr Double pointer to return read uio struct to caller
 * @return None
 */
extern void create_pipe(struct uio **wptr, struct uio **rptr){
    // Allocates memory for the pipe struct and initializes all necessary parts for the pipe
    struct pipe * p = kcalloc(1, sizeof(struct pipe));
    p-> buffer = alloc_phys_page();
    memset(p->buffer, 0, PAGE_SIZE);
    p->head = 0;
    p->tail = 0;
    p->len = 0;
    p->w = 1;
    p->r = 1;
    lock_init(&p->lock);
    condition_init(&p->r_cond, "pipe.r_cond");
    condition_init(&p->w_cond, "pipe.w_cond");
    static const struct uio_intf writeuio_intf = {
        .close = &pipeuio_close, .read = NULL, .write = &pipeuio_write};
    struct pipeuio* writeuio = kcalloc(1, sizeof(struct pipeuio));
    writeuio->uio.intf = &writeuio_intf;
    writeuio->uio.refcnt = 1;
    writeuio->pipe = p;
    writeuio->rw = 1;
    *wptr = &writeuio->uio;

    static const struct uio_intf readuio_intf = {
        .close = &pipeuio_close, .read = &pipeuio_read, .write = NULL};
    struct pipeuio* readuio = kcalloc(1, sizeof(struct pipeuio));
    readuio->uio.intf = &readuio_intf;
    readuio->uio.refcnt = 1;
    readuio->pipe = p;
    readuio->rw = 0;
    *rptr = &readuio->uio;

}



/*! @file cache.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‍‌‌‌​‌‍‌⁠​⁠⁠‌
    @brief Block cache for a storage device.
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#ifdef CACHE_TRACE
#define TRACE
#endif

#ifdef CACHE_DEBUG
#define DEBUG
#endif

#include "cache.h"

#include "conf.h"
#include "console.h"
#include "device.h"
#include "devimpl.h"
#include "error.h"
#include "heap.h"
#include "memory.h"
#include "misc.h"
#include "string.h"
#include "thread.h"
#include "intr.h"
#include <stddef.h>

#define ENTRY_FROM_PBLK(p) ((struct cache_entry*)((char*)(p) - offsetof(struct cache_entry, data)))

// INTERNAL TYPE DEFINITIONS
//

struct cache {
    struct storage* disk; //backing up device;

    size_t capacity;
    size_t used;

    struct cache_entry* head;
    struct cache_entry* tail;
};

struct cache_entry {
    // metadata
    int pos; // byte offset for the block(unique identity)
    uint8_t dirty;      // = 1 need writeback   
    uint8_t busy;       // =1 use by a thread

    struct lock e_lock; // protects the entry
    struct cache_entry* prev;
    struct cache_entry* next;

    uint8_t data[512]; // contiguous 512 bytes of memory
};

/// helpre functions
static inline void lru_detach(struct cache* c, struct cache_entry* e);
static inline void lru_insert_head(struct cache* c, struct cache_entry* e);

static struct cache_entry* cache_lookup(struct cache* c, unsigned long long pos);
static struct cache_entry* find_tail_entry(struct cache* c);

static inline void lru_detach(struct cache *c, struct cache_entry *e) {
    if (e->prev) 
        e->prev->next = e->next; 
    else 
        c->head = e->next;
    if (e->next) 
        e->next->prev = e->prev; 
    else 
        c->tail = e->prev;

    e->prev = NULL;
    e->next = NULL;
}

// every time get_block is called, the block is moved to the head.
static inline void lru_insert_head(struct cache *c, struct cache_entry *e) {
    lru_detach(c, e);

    e->next = c->head;
    if (c->head) 
        c->head->prev = e; 
    else 
        c->tail = e;
    c->head = e;
}

static struct cache_entry* cache_lookup(struct cache *c, unsigned long long pos) {
    long pie = disable_interrupts();
    for (struct cache_entry *e = c->head; e; e = e->next) {
        if (e->pos == pos) {
            restore_interrupts(pie);
            return e;
        }
    }
    restore_interrupts(pie);
    return NULL;
}

/* 
* This function loop thru the cache list reversely (from tail to head)
* and return if it finds the first cache block not in use by any I/O
*/
static struct cache_entry *find_tail_entry(struct cache *c) {
    // 优先选未使用过的 pos < 0 的 entry
    for (struct cache_entry* e = c->tail; e; e = e->prev)
        if (!e->busy && e->pos < 0)
            return e;
    //find any non-busy entry
    for (struct cache_entry *e = c->tail; e; e = e->prev) {
        if (e->busy == 0) 
            return e;
    }
    // everything is busy
    return NULL; 
}

/**
 * @brief Creates/initializes a cache with the passed backing storage device (disk) and makes it
 * available through cptr.
 * @param disk Pointer to the backing storage device.
 * @param cptr Pointererror
 * to the cache to create.
 * @return 0 on success, negative error code if 
 */


int create_cache(struct storage* disk, struct cache** cptr) {
    if (!disk || !cptr) return -EINVAL;
    struct cache *c = kcalloc(1, sizeof(*c));
    if (!c) {
        return -ENOTSUP;
    }
    c->disk = disk;
    c->capacity = CACHE_BLK_NUM;

    // build N entries in a doubly linked LRU (all invalid, refcnt=0)
    for (size_t i = 0; i < c->capacity; ++i) {
        struct cache_entry *e = kcalloc(1, sizeof(struct cache_entry));

        lock_init(&e->e_lock);

        e->dirty = 0; 
        e->busy = 0;
        e->pos = -1; 

        if (!c->head) {
            c->head = e;
            c->tail = e;
        }

        else { // append it at the end of the LRU
            e->prev = c->tail; 
            c->tail->next = e; 
            c->tail = e; }
    }

    *cptr = c;
    return 0;
}


// Need to handle the case when pos is not multiple of blksz
int cache_get_block(struct cache *c, unsigned long long pos, void **pptr) {
    if (!c || (pos % CACHE_BLKSZ) != 0 || pptr == NULL) {
        return -EINVAL;
    }

    // check if cache hit happens
    struct cache_entry *e = cache_lookup(c, pos);

    // ---------cache-hit----------
    if (e) { 
        lock_acquire(&e->e_lock);
        e->busy = 1;
        int pie = disable_interrupts();
        lru_insert_head(c, e);
        restore_interrupts(pie);

        *pptr = e->data;
        return 0;
    }

    // -------------cache-miss-----------
    //evict a not busy cache unit and replace it with the desired data
    struct cache_entry *v = find_tail_entry(c);
    if (!v) return -EBUSY;       // everything is busy          

    lock_acquire(&v->e_lock);
    if (v->busy) {                        
        lock_release(&v->e_lock);
        return -EBUSY;
    }

    // writeback if needed
    if (v->dirty && v->pos >= 0) {
        if (storage_store(c->disk, v->pos, v->data, CACHE_BLKSZ) < 0) {
            lock_release(&v->e_lock);
            return -EIO;
        }
    }

    // fetch new data
    if(storage_fetch(c->disk, pos, v->data, CACHE_BLKSZ)< 0) {
        lock_release(&v->e_lock);
        return -EIO;
    }

    v->pos = pos;
    v->dirty = 0;
    v->busy = 1;

    long pie = disable_interrupts();
    lru_insert_head(c, v);
    restore_interrupts(pie);

    *pptr = v->data;
    return 0;
}

/**
 * @brief Releases a block previously obtained from cache_get_block().
 * @param cache Pointer to the cache.
 * @param pblk Pointer to a block that was made available in cache_get_block() (which means that
 * pblk == *pptr for some pptr).
 * @param dirty Indicates whether the block has been modified (1) or not (0). If dirty == 1, the
 * block has been written to. If dirty == 0, the block has not been written to.
 * @return 0 on success, negative error code if error
 */
int cache_release_block(struct cache *cache, void *pblk, int dirty) {
    if (!cache || !pblk) return -EINVAL;
    struct cache_entry *e = ENTRY_FROM_PBLK(pblk);

    if (dirty) {
        e->dirty = 1;
        if(e->pos >= 0) {
            int rv = storage_store(cache->disk, e->pos, e->data, CACHE_BLKSZ);
            if(rv < 0) return rv;
        }
    } 
    e->busy = 0;

    lock_release(&e->e_lock);

    return 0;
}


/**
 * @brief Flushes the cache to the backing device
 * @param cache Pointer to the cache to flush
 * @return 0 on success, error code if error
 */
int cache_flush(struct cache *cache) {
    if (!cache || !cache->disk) return -EINVAL;

    long pie = disable_interrupts();

    for(struct cache_entry* e = cache->head; e; e = e->next) {
        lock_acquire(&e->e_lock);

        if(e->dirty && e->pos >= 0 && !e->busy) {
            if (storage_store(cache->disk, e->pos, e->data, CACHE_BLKSZ) >= 0) {
                e->dirty = 0;
            }
        }

        lock_release(&e->e_lock);
    }
    restore_interrupts(pie);
    return 0;
}



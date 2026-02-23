/*! @file ramdisk.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‍‌‌‌​‌‍‌⁠​⁠⁠‌
    @brief Memory-backed storage implementation
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#ifdef RAMDISK_DEBUG
#define DEBUG
#endif

#ifdef RAMDISK_TRACE
#define TRACE
#endif

#include <stddef.h>

#include "console.h"
#include "device.h"
#include "devimpl.h"
#include "error.h"
#include "heap.h"
#include "misc.h"
#include "string.h"
#include "uio.h"

#ifndef RAMDISK_NAME
#define RAMDISK_NAME "ramdisk"
#endif

// INTERNAL TYPE DEFINITIONS
//

/**
 * @brief Storage device backed by a block of memory. Allows modification of the backing memory
 * block.
 */
struct ramdisk {
    struct storage storage;  ///< Storage struct of memory storage
    void *buf;               ///< Block of memory
    size_t size;             ///< Size of memory block
};

// INTERNAL FUNCTION DECLARATIONS
//

static int ramdisk_open(struct storage *sto);
static void ramdisk_close(struct storage *sto);
static long ramdisk_fetch(struct storage *sto, unsigned long long pos, void *buf,
                          unsigned long bytecnt);
static long ramdisk_store(struct storage *sto, unsigned long long pos, const void *buf,
                          unsigned long bytecnt);
static int ramdisk_cntl(struct storage *sto, int cmd, void *arg);


// for test cases only helpers
size_t get_ramdisk_start(struct storage *sto);
size_t get_ramdisk_size(struct storage *sto);

// INTERNAL GLOBAL CONSTANTS
//

static const struct storage_intf ramdisk_intf = {
    .blksz = 1,
    .open = &ramdisk_open,
    .close = &ramdisk_close,
    .fetch = &ramdisk_fetch,
    .store = &ramdisk_store,
    .cntl = &ramdisk_cntl};

// EXPORTED FUNCTION DEFINITIONS
//

size_t get_ramdisk_start(struct storage *sto) {
    struct ramdisk* ram = (struct ramdisk*) sto;
    return (size_t)ram->buf;
}

size_t get_ramdisk_size(struct storage *sto) {
    struct ramdisk* ram = (struct ramdisk*) sto;
    return (size_t)ram->size;
}
/**
 * @brief Creates and registers a memory-backed storage device
 * @return None
 */
void ramdisk_attach() {
    // External symbols from linker script for embedded blob data
    extern char _kimg_blob_start[], _kimg_blob_end[];

    // Check if ramdisk already exists (idempotent)
    struct storage* existing = find_storage(RAMDISK_NAME, 0);
    if (existing) return; // Already attached

    // FIXME
    struct ramdisk* ram;
    size_t blob_size = (size_t)(_kimg_blob_end - _kimg_blob_start);
    ram = kcalloc(1, sizeof(struct ramdisk));
    if (!ram) return;

    ram->size = blob_size;
    ram->buf = _kimg_blob_start;

    storage_init(&ram->storage, &ramdisk_intf, blob_size);
    register_device(RAMDISK_NAME, DEV_STORAGE, &ram->storage);

}

// INTERNAL FUNCTION DEFINITIONS
//

/**
 * @brief Opens the _ramdisk_ device.
 * @param sto Storage struct pointer for memory storage
 * @return 0 on success
 */
static int ramdisk_open(struct storage *sto) {
    // FIXME
    if(sto == NULL) return -EINVAL;
    return 0;
}

/**
 * @brief Closes the _ramdisk_ device.
 * @param sto Storage struct pointer for memory storage
 */
static void ramdisk_close(struct storage *sto) {
    // FIXME
    return;
}

/**
 * @brief Reads bytecnt number of bytes from the disk and writes them to buf.
 * @details Performs proper bounds checks, then copies data from memory block to passed buffer
 * @param sto Storage struct pointer for memory storage
 * @param pos Position in storage to read from
 * @param buf Buffer to copy data from memory to
 * @param bytecnt Number of bytes to read from memory
 * @return Number of bytes successfully read
 */
static long ramdisk_fetch(struct storage *sto, unsigned long long pos, void *buf,
                          unsigned long bytecnt) {
    // FIXME
    if(sto == NULL) return -EINVAL;
    if(buf == NULL) return -EINVAL;
    if(bytecnt == 0) return 0;
    if(pos >= sto->capacity) return 0;
    
    struct ramdisk * const ram = (struct ramdisk* const) sto;
    
    // truncate bytes if it goes out of range
    if(pos + bytecnt > sto->capacity)
        bytecnt = sto->capacity - pos;
    
    // // get to the correct value to iteract with block device
    // unsigned long long start_pos = (pos / sto->intf->blksz) * sto->intf->blksz; // flooring to the multiple of blksz
    // unsigned long long end_pos = (pos + bytecnt + sto->intf->blksz - 1) / sto->intf->blksz; // ceiling to the blksz multiple
    // unsigned long long bytes_to_fetch = end_pos - start_pos;

    // ensure that the pos is the multiple

    memcpy(buf, (char*)ram->buf + pos, bytecnt);

    return (long)bytecnt;
}

/**
 * @brief Writes bytecnt number of bytes from buf to the ramdisk.
 * @details Performs proper bounds checks, then copies data from passed buffer to memory block
 * @param sto Storage struct pointer for memory storage
 * @param pos Position in storage to write to
 * @param buf Buffer to copy data from
 * @param bytecnt Number of bytes to write to memory
 * @return Number of bytes successfully written
 */
static long ramdisk_store(struct storage *sto, unsigned long long pos, const void *buf,
                          unsigned long bytecnt) {
    // FIXME
    if(sto == NULL) return -EINVAL;
    if(buf == NULL) return -EINVAL;
    if(bytecnt == 0) return 0;
    if(pos >= sto->capacity) return 0;
    
    struct ramdisk * const ram = (struct ramdisk*)sto;
    
    // truncate the bytes if it goes out of range
    if(pos + bytecnt > sto->capacity)
        bytecnt = sto->capacity - pos;

    memcpy((char*)ram->buf + pos, buf, bytecnt);
    return (long)bytecnt;
}

/**
 * @brief _cntl_ functions for memory storage.
 * @details Memory storage supports basic control operations
 * @details Any commands such as FCNTL_GETEND should pass back through the arg variable. Do not
 * directly return the value.
 * @details FCNTL_GETEND should return the capacity of the VirtIO block device in bytes.
 * @param sto Storage struct pointer for memory storage
 * @param cmd command to execute. ramdisk should support FCNTL_GETEND.
 * @param arg Argument for commands
 * @return 0 on success, error on failure or unsupported command
 */
static int ramdisk_cntl(struct storage *sto, int cmd, void *arg) {
    // FIXME
    if(sto == NULL) return -EINVAL;
    
    switch(cmd) {
    case FCNTL_GETEND:
        if(arg == NULL) return -EINVAL;
        *(unsigned long long*)arg = sto->capacity;
        return 0;
    default:
        return -ENOTSUP;
    }
}
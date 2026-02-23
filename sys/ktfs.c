/*! @file ktfs.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‍‌‌‌​‌‍‌⁠​⁠⁠‌
    @brief KTFS Implementation.
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#ifdef KTFS_TRACE
#define TRACE
#endif

#ifdef KTFS_DEBUG
#define DEBUG
#endif

#include "ktfs.h"

#include "cache.h"
#include "console.h"
#include "device.h"
#include "devimpl.h"
#include "error.h"
#include "filesys.h"
#include "fsimpl.h"
#include "heap.h"
#include "misc.h"
#include "string.h"
#include "thread.h"
#include "uio.h"
#include "uioimpl.h"

/* next commit to think about:
* shoud we hard code the root inode number
* should we wipe the data on disk when we delete inode/file
*/

    // INTERNAL TYPE DEFINITIONS
//
struct mount_context {
    struct filesystem* fs;
    struct cache* cache;
    struct ktfs_superblock* superblock; // a copy of the ktfs superblock

    unsigned long long inode_bitmap_start;
    unsigned long long bitmap_start;
    unsigned long long inode_block_start;
    unsigned long long data_block_start;
};

static struct mount_context* mnt; // Since we're only using one ktfs filesystem in this mp, a global mount_context does not trigger race condition. 

/// @brief File struct for a file in the Keegan Teal Filesystem
struct ktfs_file {
    // Fill to fulfill spec
    struct uio base;
    uint32_t filesz;
    struct ktfs_dir_entry dentry; //inode number and file name
    uint32_t pos;

};

/// @brief Listing uio struct for directory listing
struct ktfs_listing_uio {
    struct uio base;
    uint32_t dentry_index;  // Current position in directory listing
};

// INTERNAL FUNCTION DECLARATION
//

int ktfs_open(struct filesystem* fs, const char* name, struct uio** uioptr);
void ktfs_close(struct uio* uio);
int ktfs_cntl(struct uio* uio, int cmd, void* arg);
long ktfs_fetch(struct uio* uio, void* buf, unsigned long len);
long ktfs_store(struct uio* uio, const void* buf, unsigned long len);
int ktfs_create(struct filesystem* fs, const char* name);
int ktfs_delete(struct filesystem* fs, const char* name);
void ktfs_flush(struct filesystem* fs);

void ktfs_listing_close(struct uio* uio);
long ktfs_listing_read(struct uio* uio, void* buf, unsigned long bufsz);

//// helper functions/////
static uint32_t block_resolve(uint16_t ino_number, uint32_t blk_idx);
__attribute__((unused)) static int ktfs_lookup(const char* filename);
static int get_inode(const uint16_t ino_number, struct ktfs_inode* inode);

// helper for ktfs_delete
__attribute__((unused)) static int free_inode(uint16_t ino);
static int free_data_block(uint32_t blk);

// helpers for ktfs_create
static int write_inode(uint16_t ino_number, struct ktfs_inode *ino);

// helpers for ktfs_store
static int allocate_data_block(void);


static const struct uio_intf ktfs_uio_intf = {
    .close = &ktfs_close,
    .read = &ktfs_fetch,
    .write = &ktfs_store,
    .cntl = &ktfs_cntl
};

static const struct uio_intf ktfs_listing_uio_intf = {
    .close = &ktfs_listing_close,
    .read = &ktfs_listing_read
};

/**
 * @brief Mounts the file system with associated backing cache
 * @param cache Pointer to cache struct for the file system
 * @return 0 if mount successful, negative error code if error
 */
int mount_ktfs(const char* name, struct cache* cache) {
    // FIXME
    if(!name || !cache) return -EINVAL;
    void* ptr;
    int result = cache_get_block(cache, 0, &ptr);
    if(result != 0) return result;

    // Read superblock from cache
    const struct ktfs_superblock* sp = (const struct ktfs_superblock*)ptr;
    
    mnt = kcalloc(1, sizeof(struct mount_context));
    if(!mnt) {
        cache_release_block(cache, ptr, 0);
        return -ENOMEM;
    }

    mnt->fs = kcalloc(1, sizeof(struct filesystem));
    mnt->cache = cache;
    mnt->superblock = kcalloc(1, sizeof(struct ktfs_superblock));
    if(!mnt->fs || !mnt->superblock) {
        if(mnt->superblock) kfree(mnt->superblock);
        if(mnt->fs) kfree(mnt->fs);
        kfree(mnt);
        cache_release_block(cache, ptr, 0);
        return -ENOMEM;
    }

    mnt->fs->open = &ktfs_open;
    mnt->fs->create = &ktfs_create;
    mnt->fs->delete = &ktfs_delete;
    mnt->fs->flush = &ktfs_flush;

    // Copy superblock data before releasing the cache block
    mnt->superblock->block_count = sp->block_count;
    mnt->superblock->inode_bitmap_block_count = sp->inode_bitmap_block_count;
    mnt->superblock->bitmap_block_count = sp->bitmap_block_count;
    mnt->superblock->inode_block_count = sp->inode_block_count;
    mnt->superblock->root_directory_inode = sp->root_directory_inode;

    mnt->inode_bitmap_start = KTFS_BLKSZ;
    mnt->bitmap_start = mnt->inode_bitmap_start + sp->inode_bitmap_block_count * KTFS_BLKSZ;
    mnt->inode_block_start = mnt->bitmap_start + sp->bitmap_block_count * KTFS_BLKSZ;
    mnt->data_block_start = mnt->inode_block_start + sp->inode_block_count * KTFS_BLKSZ;


    cache_release_block(cache, ptr, 0);

    attach_filesystem(name, mnt->fs);

    return 0;
}

/**
 * @brief Opens a file or ls (listing) with the given name and returns a pointer to the uio through
 * the double pointer
 * @param name The name of the file to open or "\" for listing (CP3)
 * @param uioptr Will return a pointer to a file or ls (list) uio pointer through this double
 * pointer
 * @return 0 if open successful, negative error code if error
 */
int ktfs_open(struct filesystem* fs, const char* name, struct uio** uioptr) {
    // FIXME
    if(!name || !uioptr) return -EINVAL;
    if(!mnt || !mnt->cache || !mnt->superblock) {
        return -EINVAL;
    }

    // User requests a listing object
    if(!name || name[0] == '\0') {
        struct ktfs_listing_uio* listing = kcalloc(1, sizeof(struct ktfs_listing_uio));
        if(!listing) {
            return -ENOMEM;
        }
        listing->dentry_index = 0;
        *uioptr = uio_init1(&listing->base, &ktfs_listing_uio_intf);
        return 0;
    }

    uint8_t* buf;
    int rv = cache_get_block(mnt->cache, mnt->data_block_start, (void**)&buf);
    if(rv < 0) return rv;

    struct ktfs_dir_entry* dentry = (struct ktfs_dir_entry*)buf;
    for(int i = 0; i < KTFS_DENTRIES_PER_BLK; i++) {
        if(dentry[i].inode != 0 && strncmp(dentry[i].name, name, KTFS_MAX_FILENAME_LEN) == 0) {
            struct ktfs_file* file = kcalloc(1, sizeof(struct ktfs_file));
            if(!file) {
                cache_release_block(mnt->cache, buf, 0);
                return -ENOMEM;
            }
            file->dentry = dentry[i];
            file->pos = 0;
            file->base = *(uio_init1(&file->base, &ktfs_uio_intf));
            *uioptr = &file->base;

            struct ktfs_inode inode;
            int r = get_inode(dentry[i].inode, &inode);
            if(r < 0) return r;  
            file->filesz = inode.size;

            cache_release_block(mnt->cache, buf, 0);
            return 0;
        }
    }

    cache_release_block(mnt->cache, buf, 0);
    return -ENOENT;
}

/**
 * @brief Closes the file that is represented by the uio struct
 * @param uio The file io to be closed
 * @return None
 */

void ktfs_close(struct uio* uio) {
    // FIXME
    if(!uio) return;
    struct ktfs_file* file = (struct ktfs_file*)uio;
    
    kfree(file);
}

/**
 * @brief Reads data from file attached to uio into provided argument buffer
 * @param uio uio of file to be read
 * @param buf Buffer to be filled
 * @param len Number of bytes to read
 * @return Number of bytes read if successful, negative error code if error
 */

///// in this ktfs_fetch implementation, we assume the buf ends with a '\0'.Otherwise it could cause kernel panic
long ktfs_fetch(struct uio *uio, void *buf, unsigned long len) {
    if(!uio || !buf) return -EINVAL;
    if(!mnt || !mnt->cache) return -EINVAL;
    struct ktfs_file *file = (struct ktfs_file *)uio;

    if (file->pos >= file->filesz) {
        memset(buf, 0, strlen(buf));
        return -ENOTSUP; 
    }
    if (file->pos + len > file->filesz)
        len = file->filesz - file->pos;

    unsigned long bytes_left = len;
    unsigned char *dst = buf;


    while (bytes_left > 0) {
        uint32_t blk_i = file->pos / KTFS_BLKSZ; 
        uint32_t blk_idx = block_resolve(file->dentry.inode, blk_i);
        if(blk_idx == 0) return -EINVAL; // invalid block index

        void *src;
        int result = cache_get_block(mnt->cache, (mnt->data_block_start + blk_idx * KTFS_BLKSZ), &src);
        if(result != 0) return result;

        size_t start_pos = file->pos % KTFS_BLKSZ;
        size_t bytes_read = 0;
        if(start_pos + bytes_left >= KTFS_BLKSZ)
            bytes_read = KTFS_BLKSZ - start_pos;
        else 
            bytes_read = bytes_left;

        memcpy(dst, (uint8_t*)src + start_pos, bytes_read);
        // memset((uint8_t*)dst + bytes_read, 0, strlen((void*)dst) - bytes_read);

        file->pos += bytes_read;
        dst += bytes_read;  // advance the ptr on buffer a
        bytes_left -= bytes_read;

        cache_release_block(mnt->cache, src, 0);
    }

    return len;
}


/**
 * @brief Write data from the provided argument buffer into file attached to uio
 * @param uio The file to be written to
 * @param buf The buffer to be read from
 * @param len Number of bytes to write from the buffer to the file
 * @return Number of bytes written from the buffer to the file system if sucessful, negative error
 * code if error
 */
long ktfs_store(struct uio* uio, const void* buf, unsigned long len)
{
    if (!uio || !buf) return -EINVAL;
    if (!mnt || !mnt->cache) return -EINVAL;

    struct ktfs_file* file = (struct ktfs_file*)uio;
    uint32_t ino_num = file->dentry.inode;
    struct ktfs_inode inode;
    int r = get_inode(ino_num, &inode);
    if(r < 0) return r;

    unsigned long bytes_left = len;
    const uint8_t* src = (const uint8_t*)buf;

    while (bytes_left > 0)
    {
        uint32_t blk_i = file->pos / KTFS_BLKSZ;
        uint32_t blk_off = file->pos % KTFS_BLKSZ;
        uint32_t blk_idx = block_resolve(ino_num, blk_i);

        if (blk_idx == 0)
        {
            // allocate new data block
            int newblk = allocate_data_block();
            if (newblk < 0) {
                return newblk;
            }

            // Manually add the new block to the inode at logical block index blk_i
            uint32_t per_indirect = KTFS_BLKSZ / sizeof(uint32_t); // 512 / 4 = 128
            
            if (blk_i < KTFS_NUM_DIRECT_DATA_BLOCKS) {
                // Direct block
                inode.block[blk_i] = (uint32_t)newblk;
            } else {
                uint32_t adjusted_blk_i = blk_i - KTFS_NUM_DIRECT_DATA_BLOCKS;
                
                if (adjusted_blk_i < per_indirect) {
                    // Indirect block
                    if (inode.indirect == 0) {
                        // Allocate indirect block
                        int indirect_blk = allocate_data_block();
                        if (indirect_blk < 0) {
                            return indirect_blk;
                        }
                        inode.indirect = (uint32_t)indirect_blk;
                        
                        // Initialize indirect block to zero
                        uint32_t* ibuf;
                        r = cache_get_block(mnt->cache, mnt->data_block_start + (unsigned long long)indirect_blk * KTFS_BLKSZ, (void**)&ibuf);
                        if (r < 0) {
                            return r;
                        }
                        memset(ibuf, 0, KTFS_BLKSZ);
                        cache_release_block(mnt->cache, ibuf, 1);
                    }
                    
                    // Update indirect block
                    uint32_t* ibuf;
                    r = cache_get_block(mnt->cache, mnt->data_block_start + (unsigned long long)inode.indirect * KTFS_BLKSZ, (void**)&ibuf);
                    if (r < 0) {
                        return r;
                    }
                    ibuf[adjusted_blk_i] = (uint32_t)newblk;
                    cache_release_block(mnt->cache, ibuf, 1);
                } else {
                    // Doubly-indirect block
                    adjusted_blk_i -= per_indirect;
                    uint32_t per_dindirect = per_indirect * per_indirect; // 128 * 128 = 16384
                    uint32_t din_idx = adjusted_blk_i / per_dindirect;
                    uint32_t din_offset = (adjusted_blk_i % per_dindirect) / per_indirect;
                    uint32_t in_offset = adjusted_blk_i % per_indirect;
                    
                    if (din_idx >= KTFS_NUM_DINDIRECT_BLOCKS) {
                        return -ENODATABLKS; // File too large, no more data blocks available
                    }
                    
                    // Allocate doubly-indirect block if needed
                    if (inode.dindirect[din_idx] == 0) {
                        int din_blk = allocate_data_block();
                        if (din_blk < 0) {
                            return din_blk;
                        }
                        inode.dindirect[din_idx] = (uint32_t)din_blk;
                        
                        // Initialize doubly-indirect block to zero
                        uint32_t* din_buf;
                        r = cache_get_block(mnt->cache, mnt->data_block_start + (unsigned long long)din_blk * KTFS_BLKSZ, (void**)&din_buf);
                        if (r < 0) {
                            return r;
                        }
                        memset(din_buf, 0, KTFS_BLKSZ);
                        cache_release_block(mnt->cache, din_buf, 1);
                    }
                    
                    // Get doubly-indirect block
                    uint32_t* din_buf;
                    r = cache_get_block(mnt->cache, mnt->data_block_start + (unsigned long long)inode.dindirect[din_idx] * KTFS_BLKSZ, (void**)&din_buf);
                    if (r < 0) {
                        return r;
                    }
                    
                    // Allocate indirect block if needed
                    uint32_t in_blk_idx = din_buf[din_offset];
                    if (in_blk_idx == 0) {
                        int in_blk = allocate_data_block();
                        if (in_blk < 0) {
                            cache_release_block(mnt->cache, din_buf, 0);
                            return in_blk;
                        }
                        in_blk_idx = (uint32_t)in_blk;
                        din_buf[din_offset] = in_blk_idx;
                        
                        // Initialize indirect block to zero
                        uint32_t* in_buf;
                        r = cache_get_block(mnt->cache, mnt->data_block_start + (unsigned long long)in_blk * KTFS_BLKSZ, (void**)&in_buf);
                        if (r < 0) {
                            cache_release_block(mnt->cache, din_buf, 1);
                            return r;
                        }
                        memset(in_buf, 0, KTFS_BLKSZ);
                        cache_release_block(mnt->cache, in_buf, 1);
                    }
                    cache_release_block(mnt->cache, din_buf, 1);
                    
                    // Update indirect block with new data block
                    uint32_t* in_buf;
                    r = cache_get_block(mnt->cache, mnt->data_block_start + (unsigned long long)in_blk_idx * KTFS_BLKSZ, (void**)&in_buf);
                    if (r < 0) {
                        return r;
                    }
                    in_buf[in_offset] = (uint32_t)newblk;
                    cache_release_block(mnt->cache, in_buf, 1);
                }
            }
            
            // Write the updated inode back to disk
            r = write_inode(ino_num, &inode);
            if (r < 0) {
                return r;
            }
            
            // Update blk_idx to the newly allocated block
            blk_idx = (uint32_t)newblk;
        }

        void* blk_ptr;
        int res = cache_get_block(
            mnt->cache,
            mnt->data_block_start + blk_idx * KTFS_BLKSZ,
            &blk_ptr
        );
        if (res < 0) {
            return res;
        }
        unsigned long chunk = KTFS_BLKSZ - blk_off;
        if (chunk > bytes_left)
            chunk = bytes_left;
        memcpy((uint8_t*)blk_ptr + blk_off, src, chunk);

        file->pos += chunk;
        src += chunk;
        bytes_left -= chunk;

        cache_release_block(mnt->cache, blk_ptr, 1);
    }

    // Update file size if position increased
    if (file->pos > file->filesz) {
        file->filesz = file->pos;
        // Reload inode to get latest version before updating size
        r = get_inode(ino_num, &inode);
        if (r < 0) {
            return r;
        }
        inode.size = file->filesz;
        r = write_inode(ino_num, &inode);
        if (r < 0) {
            return r;
        }
    }

    return len;
}

/*
* 1. Load the inode bitmap block to find an unused inode. 
* 2. mark the inode bit and return the inode number
* 3. given the inode number, find the inode block and block offset
* 4. write the inode, set inode size to 0
* 5. load the root inode, find the root inode size, caculate number of dentries in use
*   from there, calculate the dentry block number,
*   from there, load the data block bitmap, if the dentry block is not allocated, allocate the dentry block
* 
* 6. add the dentry at one slot past the number of dentries
* 7. update the number of dentries in use in root inode
* 8. calculate the dentries block
*/

int ktfs_create(struct filesystem* fs, const char* name) {
    if (!name || !mnt || !mnt->cache)
        return -EINVAL;

    // Cache block pointers (will be set by cache_get_block)
    uint8_t* buf1 = NULL;
    uint8_t* buf2 = NULL;
    // Only byte_buf needs to be heap-allocated since it's used for temporary storage
    uint8_t* byte_buf = kmalloc(1);
    if(!byte_buf) return -ENOMEM;
    int rv = -1; // return value holder

    // 1. Find an unused inode & mark the inode in use
    // 2. mark the inode bit and return the inode number
    uint16_t ino = 0;
    for(int i = 0; i < mnt->superblock->inode_bitmap_block_count; i++) {
        int result = cache_get_block(mnt->cache, mnt->inode_bitmap_start + i * KTFS_BLKSZ, (void**)&buf1);
        if(result != 0) {
            continue; // Skip this block on error
        }

        for(int bit_i = 0; bit_i < 512*8; bit_i++) {
            int byte_idx = bit_i / 8;
            int bit_idx = bit_i % 8;

            // found an inode not in use
            if((buf1[byte_idx] & (1 << bit_idx)) == 0) {
                ino = bit_i + i * KTFS_BITS_PER_BLK;
                buf1[byte_idx] |= (1 << bit_idx); // set the bit
                break;
            }
        }
        cache_release_block(mnt->cache, buf1, 1);
    }

    // 3. given the inode number, calculate the inode block and block offset
    // 4. write the inode, set the inode size to 0
    struct ktfs_inode inode;
    memset(&inode, 0, sizeof(struct ktfs_inode));
    inode.size = 0;

    uint32_t inodes_per_blk = KTFS_INODES_PER_BLK;
    uint32_t block_index = ino / inodes_per_blk;
    uint32_t offset = ino % inodes_per_blk;
    
    int result = cache_get_block(mnt->cache, mnt->inode_block_start + block_index * KTFS_BLKSZ, (void**)&buf1);
    if(result != 0) {
        kfree(byte_buf);
        return result;
    }

    memcpy(buf1 + offset * KTFS_INOSZ, &inode, KTFS_INOSZ);

    cache_release_block(mnt->cache, buf1, 1);

    // 5. load the root inode, find the root inode size, calculate number of dentries in use
    struct ktfs_inode root_inode;
    rv = cache_get_block(mnt->cache, mnt->inode_block_start, (void**)&buf1);
    memcpy(&root_inode, buf1, KTFS_INOSZ);
    int dentries_in_use = root_inode.size / KTFS_DENSZ;

    // from there, calculate the dentry block number
    uint32_t dentry_blk_idx = dentries_in_use / KTFS_DENTRIES_PER_BLK;
    uint32_t dentry_blk_off = dentries_in_use % KTFS_DENTRIES_PER_BLK;  
    uint32_t dentries_phys_idx = block_resolve(0, dentry_blk_idx);

    // from there, load data block bitmap, if that dentry block is not allocated, allocate the data block
    int blk_cnt = 0;
    uint32_t byte_idx= 0;
    uint32_t bit_idx = 0;
    for(uint32_t i = 0; i < mnt->superblock->bitmap_block_count; i++){
        rv = cache_get_block(mnt->cache, mnt->bitmap_start + i * KTFS_BLKSZ, (void**)&buf2);
        if(rv < 0) {
            kfree(byte_buf);
            return rv;
        }

        for(uint32_t j = 0; j < 512*8; j++){
            byte_idx = j / 8;
            bit_idx = j % 8;
            if(blk_cnt == dentries_phys_idx) {
                memcpy(byte_buf, buf2+byte_idx, 1);
                if(((*byte_buf) & (1 << bit_idx)) == 0) {
                    (*byte_buf) |= (1 << bit_idx);
                    memcpy(buf2+byte_idx, buf2, 1);
                    rv = cache_release_block(mnt->cache, buf2, 1);
                    if(rv < 0) {
                        kfree(byte_buf);
                        return rv;
                    }
                    goto end_loop;
                }
                else {
                    rv = cache_release_block(mnt->cache, (void*)buf2, 0);
                    if(rv < 0) {
                        kfree(byte_buf);
                        return rv;
                    }
                    goto end_loop;
                }
            }
            blk_cnt++;
        }
        rv = cache_release_block(mnt->cache, buf2, 0);
        if(rv < 0) {
            kfree(byte_buf);
            return rv;
        }
    }
    end_loop:
    root_inode.size += KTFS_DENSZ;
    memcpy(buf1, &root_inode, KTFS_INOSZ);
    cache_release_block(mnt->cache, buf1, 1);

    // // edge-case handling: iterate thru all the dentry data blocks to see if the file is already created
    // for(int i = 0; i < dentry_blk_idx + 1; i++) {
    //     rv = cache_get_block(mnt->cache, mnt->data_block_start + i * KTFS_BLKSZ, (void**)&buf6);
    //     if(rv < 0) return rv;

    //     struct ktfs_dir_entry dentry_temp;
    //     for(int j = 0; j < KTFS_DENTRIES_PER_BLKl j++) {
    //         memcpy(&dentry_temp, &buf6[j * KTFS_DENSZ], KTFS_DENSZ);
    //         if(strncmp(dentry_temp.name, name) ==0){ // already created

    //         }
    //     }
    // }

    // 6. add the dentry at one slot past the dentry size
    rv = cache_get_block(mnt->cache, mnt->data_block_start + dentries_phys_idx * KTFS_BLKSZ, (void**)&buf1);
    if(rv < 0) {
        kfree(byte_buf);
        return rv;
    }

    struct ktfs_dir_entry dentry;
    dentry.inode = ino;
    strncpy(dentry.name, name, KTFS_MAX_FILENAME_LEN);
    memcpy(buf1 + dentry_blk_off * KTFS_DENSZ, &dentry, KTFS_DENSZ);
    rv = cache_release_block(mnt->cache, (void*)buf1, 1);
    if(rv < 0) {
        kfree(byte_buf);
        return rv;
    }

    kfree(byte_buf);
    return 0;
}


/**
 * @brief Deletes a certain file from the file system with the given name
 * @param fs The file system to delete the file from
 * @param name The name of the file to be deleted
 * @return 0 if successful, negative error code if error
 */

// 1. load the root inode, find the root inode size, calculate the number of dentries in use
// 2. iterate thru all the dentry (1 - number of dentries in use) to find the dentry of the file
// 3. if the dentry is found, clear the dentry. the move all the other dentries one slot back
// 4. update the number of dentries in use in root inode
// 5. load the inode number, write the inode, load the inode bitmap and clear the inode bit
// 6. load the corresponding inode, 
// 7. free all data blocks associated with the inode (clear the data block, unmap it on bitmap)

 int ktfs_delete(struct filesystem* fs, const char* name) {
    // Parameter validation
    if (!name) {
        return -EINVAL;
    }
    if (!mnt || !mnt->cache || !mnt->superblock) {
        return -EINVAL;
    }
    (void)fs; // fs is not used, mnt is global

    // temporary holders
    uint8_t* buf = NULL;
    uint8_t* buf2 = NULL;

    uint8_t* buf1 = NULL;

    // 1. load the root inode, find the root inode size, calculate the number of dentries in use
    struct ktfs_inode root_inode;
    int rv = get_inode(0, &root_inode);
    if(rv < 0) return rv;

    uint32_t dentries_in_use = root_inode.size / KTFS_DENSZ;

    // 2. iterate thru all dentry blocks to find the dentry of the file
    // temporary holders
    int found = -1;
    uint32_t dentry_blk_idx = 0;
    uint32_t dentry_blk_off = 0;
    uint32_t phys_blk_idx = 0;
    struct ktfs_dir_entry dentry_found;
    for(int i = 0; i < dentries_in_use; i++) {
        dentry_blk_idx = i / KTFS_DENTRIES_PER_BLK;
        dentry_blk_off = i % KTFS_DENTRIES_PER_BLK;
        phys_blk_idx = block_resolve(0, dentry_blk_idx);
        rv = cache_get_block(mnt->cache, mnt->data_block_start + phys_blk_idx * KTFS_BLKSZ, (void**)&buf);
        if(rv < 0) return rv;

        memcpy(&dentry_found, buf + dentry_blk_off * KTFS_DENSZ, KTFS_DENSZ);
        if(dentry_found.inode != 0 && strncmp(dentry_found.name, name, KTFS_MAX_FILENAME_LEN) == 0) {
            found = i;
            cache_release_block(mnt->cache, buf, 0);
            break;
        }
        cache_release_block(mnt->cache, buf, 0);
    }

    // 2. move the following dentries one slot front
    if(found == -1) {
        return -ENOENT;
    }

    if(found == dentries_in_use - 1) {
        // Get the block again since buf was released in the loop
        dentry_blk_idx = found / KTFS_DENTRIES_PER_BLK;
        dentry_blk_off = found % KTFS_DENTRIES_PER_BLK;
        phys_blk_idx = block_resolve(0, dentry_blk_idx);
        rv = cache_get_block(mnt->cache, mnt->data_block_start + phys_blk_idx * KTFS_BLKSZ, (void**)&buf);
        if(rv < 0) return rv;
        memset(buf + dentry_blk_off * KTFS_DENSZ, 0, KTFS_DENSZ);
        cache_release_block(mnt->cache, buf, 1);
        goto update_root_inode;
    }

    uint32_t dentry_next_blk_idx = 0;
    uint32_t dentry_next_blk_off = 0;
    uint32_t dentry_next_phys_blk_idx = 0;

    for(int j = found; j < dentries_in_use - 1; j++) {
        dentry_blk_idx = j / KTFS_DENTRIES_PER_BLK;
        dentry_blk_off = j % KTFS_DENTRIES_PER_BLK;
        phys_blk_idx = block_resolve(0, dentry_blk_idx);

        dentry_next_blk_idx = (j + 1) / KTFS_DENTRIES_PER_BLK;
        dentry_next_blk_off = (j + 1) % KTFS_DENTRIES_PER_BLK;
        dentry_next_phys_blk_idx = block_resolve(0, dentry_next_blk_idx);

        // Get current block
        rv = cache_get_block(mnt->cache, mnt->data_block_start + phys_blk_idx * KTFS_BLKSZ, (void**)&buf);
        if(rv < 0) return rv;

        // Get next block
        if(dentry_blk_idx == dentry_next_blk_idx) {
            // Same block - reuse buf
            buf2 = buf;
        } else {
            rv = cache_get_block(mnt->cache, mnt->data_block_start + dentry_next_phys_blk_idx * KTFS_BLKSZ, (void**)&buf2);
            if(rv < 0) {
                cache_release_block(mnt->cache, buf, 0);
                return rv;
            }
        }

        // Copy next dentry to current position
        struct ktfs_dir_entry* src_dentry = (struct ktfs_dir_entry*)(buf2 + dentry_next_blk_off * KTFS_DENSZ);
        struct ktfs_dir_entry* dst_dentry = (struct ktfs_dir_entry*)(buf + dentry_blk_off * KTFS_DENSZ);
        memcpy(dst_dentry, src_dentry, KTFS_DENSZ);

        // Release blocks
        if(dentry_blk_idx == dentry_next_blk_idx) {
            // Same block - only release once
            rv = cache_release_block(mnt->cache, buf, 1);
            if(rv < 0) return rv;
        } else {
            rv = cache_release_block(mnt->cache, buf, 1);
            if(rv < 0) return rv;
            rv = cache_release_block(mnt->cache, buf2, 1);
            if(rv < 0) return rv;
        }
    }

    // Clear the last dentry slot
    if(dentries_in_use > 0) {
        uint32_t last_blk_idx = (dentries_in_use - 1) / KTFS_DENTRIES_PER_BLK;
        uint32_t last_blk_off = (dentries_in_use - 1) % KTFS_DENTRIES_PER_BLK;
        uint32_t last_phys = block_resolve(0, last_blk_idx);
        rv = cache_get_block(mnt->cache, mnt->data_block_start + last_phys * KTFS_BLKSZ, (void**)&buf);
        if(rv < 0) return rv;
        memset(buf + last_blk_off * KTFS_DENSZ, 0, KTFS_DENSZ);
        rv = cache_release_block(mnt->cache, buf, 1);
        if(rv < 0) return rv;
    }

    // 3. decrement the root inode size and write the root inode back to the disk
update_root_inode:
    root_inode.size -= KTFS_DENSZ;
    
    // Calculate root inode (inode 0) block index and offset
    int inodes_per_blk = KTFS_INODES_PER_BLK;
    int root_block_index = 0 / inodes_per_blk;
    int root_offset = 0 % inodes_per_blk;
    
    rv = cache_get_block(mnt->cache, mnt->inode_block_start + root_block_index * KTFS_BLKSZ, (void**)&buf1);
    if(rv < 0) return rv;
    memcpy(buf1 + root_offset * KTFS_INOSZ, &root_inode, KTFS_INOSZ);
    rv = cache_release_block(mnt->cache, buf1, 1);
    if(rv < 0) return rv;

    // 4. load the inode corresponding to the found dentry
    uint16_t ino_number = dentry_found.inode;
    struct ktfs_inode inode;
    rv = get_inode(ino_number, &inode);
    if(rv < 0) return rv;

    // 4. free all direct data blocks
    int blocks = ROUND_UP(inode.size, KTFS_BLKSZ) / KTFS_BLKSZ;
    for(int i = 0; i < KTFS_NUM_DIRECT_DATA_BLOCKS && blocks > 0; i++) {
        if(inode.block[i] != 0) {
            rv = cache_get_block(mnt->cache, mnt->data_block_start + inode.block[i] * KTFS_BLKSZ, (void**)&buf);
            if(rv < 0) {
                cache_release_block(mnt->cache, (void*)buf, 0);
                return rv;
            }
            memset(buf, 0, KTFS_BLKSZ);
            rv = cache_release_block(mnt->cache, buf, 1);
            if(rv < 0) return rv;
            free_data_block(inode.block[i]);
        }
        blocks--;
    }

    // 5. free indirect data blocks
    if(inode.indirect != 0 && blocks > 0) {
        uint32_t *indbuf;
        rv = cache_get_block(mnt->cache, mnt->data_block_start + inode.indirect * KTFS_BLKSZ, (void**)&indbuf);
        if(rv < 0) return rv;

        for(int i = 0; i < KTFS_BLKSZ / 4 && blocks > 0; i++) {
            if(indbuf[i] != 0) {
                rv = cache_get_block(mnt->cache, mnt->data_block_start + indbuf[i] * KTFS_BLKSZ, (void**)&buf);
                if(rv < 0) {
                    cache_release_block(mnt->cache, (void*)indbuf, 0);
                    return rv;
                }
                memset(buf, 0, KTFS_BLKSZ);
                rv = cache_release_block(mnt->cache, buf, 1);
                if(rv < 0) return rv;
                free_data_block(indbuf[i]);
                blocks--;
            }
        }
        cache_release_block(mnt->cache, (void*)indbuf, 0);
        free_data_block(inode.indirect);
    }

    // 6. free doubly-indirect data blocks
    for(int di = 0; di < KTFS_NUM_DINDIRECT_BLOCKS && blocks > 0; di++) {
        uint32_t dind_blk = inode.dindirect[di];
        if(dind_blk == 0) continue;

        uint32_t *dinbuf;
        rv = cache_get_block(mnt->cache, mnt->data_block_start + dind_blk * KTFS_BLKSZ, (void**)&dinbuf);
        if(rv < 0) return rv;

        for(int i = 0; i < KTFS_BLKSZ / 4 && blocks > 0; i++) {
            uint32_t in_blk = dinbuf[i];
            if(in_blk == 0) continue;

            uint32_t *inbuf;
            rv = cache_get_block(mnt->cache, mnt->data_block_start + in_blk * KTFS_BLKSZ, (void**)&inbuf);
            if(rv < 0) {
                cache_release_block(mnt->cache, (void*)dinbuf, 0);
                return rv;
            }

            for(int j = 0; j < KTFS_BLKSZ / 4 && blocks > 0; j++) {
                if(inbuf[j] != 0) {
                    rv = cache_get_block(mnt->cache, mnt->data_block_start + inbuf[j] * KTFS_BLKSZ, (void**)&buf);
                    if(rv < 0) {
                        cache_release_block(mnt->cache, (void*)inbuf, 0);
                        return rv;
                    }
                    memset(buf, 0, KTFS_BLKSZ);
                    rv = cache_release_block(mnt->cache, buf, 1);
                    if(rv < 0) return rv;
                    free_data_block(inbuf[j]);
                    blocks--;
                }
            }
            memset(inbuf, 0, KTFS_BLKSZ);
            cache_release_block(mnt->cache, (void*)inbuf, 1);
            free_data_block(dinbuf[i]);
        }
        memset(dinbuf, 0, KTFS_BLKSZ);
        cache_release_block(mnt->cache, (void*)dinbuf, 1);
        free_data_block(dind_blk);
    }

    // 7. write the inode back to the disk (clear it)
    uint32_t ino_blk_idx = ino_number / KTFS_INODES_PER_BLK;
    uint32_t ino_blk_off = ino_number % KTFS_INODES_PER_BLK;
    rv = cache_get_block(mnt->cache, mnt->inode_block_start + ino_blk_idx * KTFS_BLKSZ, (void**)&buf);
    if(rv < 0) return rv;
    memset(buf + ino_blk_off * KTFS_INOSZ, 0, KTFS_INOSZ);
    rv = cache_release_block(mnt->cache, buf, 1);
    if(rv < 0) return rv;

    // 8. unmark the inode bit in the inode bitmap
    uint32_t ino_bitmap_blk_idx = ino_number / KTFS_BITS_PER_BLK;
    uint32_t ino_bitmap_byte_idx = (ino_number % KTFS_BITS_PER_BLK) / 8;
    uint32_t ino_bitmap_bit_idx = (ino_number % KTFS_BITS_PER_BLK) % 8;

    rv = cache_get_block(mnt->cache, mnt->inode_bitmap_start + ino_bitmap_blk_idx * KTFS_BLKSZ, (void**)&buf);
    if(rv < 0) return rv;
    
    uint8_t byte_val = buf[ino_bitmap_byte_idx];
    if((byte_val & (1 << ino_bitmap_bit_idx)) == 0) { // the inode bit is already unmarked
        cache_release_block(mnt->cache, buf, 0);
        return -ENOENT;
    }
    byte_val &= ~(1 << ino_bitmap_bit_idx); // unmark the inode bit
    buf[ino_bitmap_byte_idx] = byte_val;
    rv = cache_release_block(mnt->cache, buf, 1);
    if(rv < 0) return rv;

    return 0;
}

/**
 * @brief Given a file io object, a specific command, and possibly some arguments, execute the
 * corresponding functions
 * @details Any commands such as (FCNTL_GETEND, FCNTL_GETPOS, ...) should pass back through the arg
 * variable. Do not directly return the value.
 * @details FCNTL_GETEND should pass back the size of the file in bytes through the arg variable.
 * @details FCNTL_SETEND should set the size of the file to the value passed in through arg.
 * @details FCNTL_GETPOS should pass back the current position of the file pointer in bytes through
 * the arg variable.
 * @details FCNTL_SETPOS should set the current position of the file pointer to the value passed in
 * through arg.
 * @param uio the uio object of the file to perform the control function
 * @param cmd the operation to execute. KTFS should support FCNTL_GETEND, FCNTL_SETEND (CP2),
 * FCNTL_GETPOS, FCNTL_SETPOS.
 * @param arg the argument to pass in, may be different for different control functions
 * @return 0 if successful, negative error code if error
 */
int ktfs_cntl(struct uio* uio, int cmd, void* arg) {
    struct ktfs_file* file = (struct ktfs_file*)uio;
    if (!file || !arg) return -EINVAL;

    switch (cmd) {
    case FCNTL_GETPOS:  
        *(unsigned long long*)arg = file->pos;      
        return 0;
    case FCNTL_SETPOS: {
        unsigned long long p = *(unsigned long long*)arg;
        if (p > file->filesz) return -EINVAL;  
        file->pos = (uint32_t)p;
        return 0;
    }
    case FCNTL_SETEND: {
        unsigned long long p = *(unsigned long long*)arg;
        file->filesz = (uint32_t)p;
        return 0;
    }
    case FCNTL_GETEND:  
        *(unsigned long long*)arg = file->filesz;   
        return 0;

    default: 
        return -EINVAL;
    }
}

/**
 * @brief Flushes the cache to the backing device
 * @return 0 if flush successful, negative error code if error
 */
void ktfs_flush(struct filesystem* fs) {
    // KTFS only interacts with the cache. If the cache has any dirty, unpinned
    // blocks (data or metadata), this will write them back to the backing device.
    // We ignore fs here because the mount context (mnt) already holds the cache.
    (void)fs;

    if (!mnt || !mnt->cache) return;   
    (void)cache_flush(mnt->cache);    
}

/**
 * @brief Closes the listing device represented by the uio pointer
 * @param uio The uio pointer of ls
 * @return None
 */
void ktfs_listing_close(struct uio* uio) {
    if(!uio) return;
    struct ktfs_listing_uio* listing = (struct ktfs_listing_uio*)uio;
    kfree(listing);
}

/**
 * @brief Reads all of the files names in the file system using ls and copies them into the
 * providied buffer
 * @param uio The uio pointer of ls
 * @param buf The buffer to copy the file names to
 * @param bufsz The size of the buffer
 * @return The size written to the buffer
 */
long ktfs_listing_read(struct uio* uio, void* buf, unsigned long bufsz) {
    if(!uio || !buf || !mnt || !mnt->cache || !mnt->superblock) {
        return -EINVAL;
    }

    struct ktfs_listing_uio* listing = (struct ktfs_listing_uio*)uio;

    // Get root inode to find out how many dentries exist
    struct ktfs_inode root_inode;
    int r = get_inode(mnt->superblock->root_directory_inode, &root_inode);
    if(r < 0) return r;

    uint32_t total_dentries = root_inode.size / KTFS_DENSZ;
    // dentry index is out of bounds
    if(listing->dentry_index >= total_dentries) {
        return 0;  
    }

    // Find the next valid dentry 
    while(listing->dentry_index < total_dentries) {
        uint32_t dentry_blk_idx = listing->dentry_index / KTFS_DENTRIES_PER_BLK;
        uint32_t dentry_blk_off = listing->dentry_index % KTFS_DENTRIES_PER_BLK;

        // Load the block containing this dentry
        uint32_t phys_blk_idx = block_resolve(mnt->superblock->root_directory_inode, dentry_blk_idx);
        if(phys_blk_idx == 0) {
            return -EINVAL;
        }
        
        uint8_t* dentry_buf;
        r = cache_get_block(mnt->cache, mnt->data_block_start + phys_blk_idx * KTFS_BLKSZ, (void**)&dentry_buf);
        if(r < 0) {
            return r;
        }

        struct ktfs_dir_entry* dentry = (struct ktfs_dir_entry*)(dentry_buf + dentry_blk_off * KTFS_DENSZ);
        
        if(dentry->inode != 0) {
            // Found a valid entry, copy the name
            size_t name_len = strlen(dentry->name);
            if(name_len >= bufsz) {
                name_len = bufsz - 1;
            }
            strncpy((char*)buf, dentry->name, bufsz);
            ((char*)buf)[name_len] = '\0';
            
            listing->dentry_index++;
            cache_release_block(mnt->cache, dentry_buf, 0);
            return name_len;
        }

        listing->dentry_index++;
        cache_release_block(mnt->cache, dentry_buf, 0);
    }

    return 0;  
}


/** 
* Every time we open/fetch a file, we know the 
* @return data block index on disk
*/
uint32_t block_resolve(uint16_t ino_number, uint32_t blk_idx) {
    struct ktfs_inode ino;
    int r = get_inode(ino_number, &ino);
    if(r < 0) return 0;


    uint32_t per_indirect = KTFS_BLKSZ / sizeof(uint32_t);
    uint32_t result_block = 0;

    if (blk_idx < KTFS_NUM_DIRECT_DATA_BLOCKS) {
        result_block = ino.block[blk_idx];
        return result_block;

    }

    blk_idx -= KTFS_NUM_DIRECT_DATA_BLOCKS;

    // Indirect
    if (blk_idx < per_indirect) {
        if(ino.indirect == 0) {
            return 0;
        }
        uint32_t* ptrs = NULL;
        int result = cache_get_block(mnt->cache, mnt->data_block_start + (unsigned long long)ino.indirect * KTFS_BLKSZ, (void**)&ptrs);
        if(result != 0) {
            return 0;
        }
        uint32_t v = ptrs[blk_idx];
        cache_release_block(mnt->cache, (void*)ptrs, 0);
        return v;
    }

    blk_idx -= per_indirect;

    // Double-indirect
    uint32_t per_dindirect = per_indirect * per_indirect; // how many data blocks can a dindirect support
    uint32_t din_idx = blk_idx / per_dindirect;  
    uint32_t din_offset = (blk_idx % per_dindirect) / per_indirect; // offset into the dindirect to getthe correct indirect

    if (din_idx >= KTFS_NUM_DINDIRECT_BLOCKS) {
        return 0;
    }

    if(ino.dindirect[din_idx] == 0) {
        return 0;
    }
    uint32_t* din = NULL;   // buffer storing the dindirect data block at block idx dindirect[din_idx] 
    int result = cache_get_block(mnt->cache, mnt->data_block_start + (unsigned long long)ino.dindirect[din_idx] * KTFS_BLKSZ, (void**)&din);
    if(result != 0) {
        return 0;
    }
    uint32_t indirect_blk = din[din_offset];     // indirect block idx                
    cache_release_block(mnt->cache, (void*)din, 0);

    if(indirect_blk == 0) {
        return 0;
    }
    uint32_t* in = NULL;   
    uint32_t in_offset = (blk_idx % per_dindirect) % per_indirect;   // offset into the indirect data block to get the correct direct block idx                  
    result = cache_get_block(mnt->cache, mnt->data_block_start + (unsigned long long)indirect_blk * KTFS_BLKSZ, (void**)&in);
    if(result != 0) {
        return 0;
    }
    uint32_t direct = in[in_offset];
    cache_release_block(mnt->cache, (void*)in, 0);
    return direct;
}

/** 
* @brief This function looks for a filename in the file system and returns the corresponding dentry for that file
* @details The functino will iterate thru all dentries pointed by the root inode
* @param filename is the the name of the file, maximum length 13B, 1B for the null terminator
* @return Return the corresponding inode number if the file exists. Return error code if the file does not exist
*/
__attribute__((unused)) static int ktfs_lookup(const char* filename) {
    if (!mnt || !mnt->superblock || !mnt->cache)
        return -EINVAL;

    // bare filename
    const char* bare = strrchr(filename, '/');
    bare = (bare ? bare + 1 : filename);

    struct ktfs_inode root;
    int r = get_inode(mnt->superblock->root_directory_inode, &root);
    if(r < 0) return r;

    uint32_t blk_idx = root.block[0];
    void* buf;
    r = cache_get_block(mnt->cache,
        mnt->data_block_start + (unsigned long long)blk_idx * KTFS_BLKSZ,
        &buf);
    if (r != 0) {
        return r;
    }

    struct ktfs_dir_entry d;
    for (size_t i = 0; i < KTFS_DENTRIES_PER_BLK; i++) {
        memcpy(&d, (uint8_t*)buf + i * KTFS_DENSZ, KTFS_DENSZ);
        if (d.inode != 0) {
            if (strcmp(d.name, bare) == 0) {
                cache_release_block(mnt->cache, (void*)buf, 0);
                return d.inode;
            }
        }
    }

    cache_release_block(mnt->cache, (void*)buf, 0);
    return -ENOENT;
}


static int get_inode(const uint16_t ino_number, struct ktfs_inode* inode) {
    if(!mnt || !mnt->cache) {
        return -EINVAL;
    }
    int temp1 = KTFS_INODES_PER_BLK;
    int temp2 = KTFS_INOSZ;
    int temp3 = KTFS_BLKSZ;

    int ino_blk = ino_number / temp1;
    int ino_off = ino_number % temp1;
    unsigned long long pos = ino_blk * temp3 + mnt->inode_block_start;

    void* buf;
    int result = cache_get_block(mnt->cache, pos, &buf);
    if(result != 0) {
        return -EINVAL;
    }
    
    memcpy(inode, (uint8_t*)buf + ino_off * temp2, temp2);
    cache_release_block(mnt->cache, (void*)buf, 0);
    return 0;
}

//////// helper for ktfs_delete //

/**
* @brief 1. locate the inode bitmap and unmark the inode
*        2. free the inode struct from heap
* @param ino is the inode number of the inode to be free
* @return 0 if success, error code otherwies
*/
__attribute__((unused)) static int free_inode(uint16_t ino) {
    if(!mnt || !mnt->cache) {
        return -EINVAL;
    }
    int temp1 = KTFS_BITS_PER_BLK;
    int temp2 = KTFS_BLKSZ;
    // 1. LOAD the inode bitmap
    uint8_t* buf;
    uint16_t bitmap_idx = ino /temp1;
    int result = cache_get_block(mnt->cache, mnt->inode_bitmap_start + bitmap_idx * temp2, (void**)&buf);
    if(result != 0) {
        return result;
    }

    // 2. clears the inode bit
    uint16_t bit_off = ino % temp1;
    int byte_idx = bit_off / 8;
    int bit_idx = bit_off % 8;
    buf[byte_idx] &= ~(1 << bit_idx);

    // 3. Release the dirty
    cache_release_block(mnt->cache, (void*)buf, 1);
    return 0;
}

/**
* @brief load the data block bitmap and clears the bit
* @param blk is the data block number 
* @return 0 if success, negative otherwise
*/
static int free_data_block(uint32_t blk) {
    if(!mnt || !mnt->cache) {
        return -EINVAL;
    }
    
    // 1. LOAD the data block bitmap
    uint8_t* buf;
    uint16_t bitmap_idx = blk / KTFS_BITS_PER_BLK;
    int result = cache_get_block(mnt->cache, mnt->bitmap_start + bitmap_idx * KTFS_BLKSZ, (void**)&buf);
    if(result != 0) {
        return result;
    }

    // 2. clears the data block bit
    uint16_t bit_off = blk % KTFS_BITS_PER_BLK;
    int byte_idx = bit_off / 8;
    int bit_idx = bit_off % 8;
    buf[byte_idx] &= ~(1 << bit_idx);

    // 3. Release the dirty
    cache_release_block(mnt->cache, buf, 1);
    return 0;
}
    

// static uint32_t add_data_blocks() { //// to be implemented
//     int datablock_count = mnt->data
//     return 0;
// }


/**
 * @brief allocate one free data block from the data bitmap
 * @return data block index (>= 0) on success, negative error code on failure
 */
static int allocate_data_block(void)
{
    if (!mnt || !mnt->cache || !mnt->superblock)
        return -EINVAL;

    uint8_t* buf;
    uint32_t blk_idx = 0;

    // Iterate over all data bitmap blocks
    for (uint32_t b = 0; b < mnt->superblock->bitmap_block_count; b++)
    {
        // Load bitmap block
        int result = cache_get_block(
            mnt->cache,
            mnt->bitmap_start + b * KTFS_BLKSZ,
            (void**)&buf
        );
        if (result < 0)
            continue;

        // Scan this bitmap block
        for (uint32_t bit = 0; bit < KTFS_BITS_PER_BLK; bit++)
        {
            uint32_t byte_i = bit / 8;
            uint32_t bit_i  = bit % 8;

            // free block found
            if ((buf[byte_i] & (1 << bit_i)) == 0)
            {
                blk_idx = bit + b * KTFS_BITS_PER_BLK;
                
                // Block 0 is valid (it's the root dentry block)
                // No need to skip it
                
                // allocate = set bit
                buf[byte_i] |= (1 << bit_i);
                cache_release_block(mnt->cache, buf, 1);

                return blk_idx;   // logical block index
            }
        }

        // no free bit in this bitmap block
        cache_release_block(mnt->cache, buf, 0);
    }

    // No free block anywhere
    return -ENOTSUP;
}  

static int write_inode(uint16_t ino_number, struct ktfs_inode *ino)
{
    if(!mnt || !mnt->cache || !ino)
        return -EINVAL;
    
    // Calculate block index and offset
    int inodes_per_blk = KTFS_INODES_PER_BLK;
    int block_index = (int)ino_number / inodes_per_blk;
    int offset = (int)ino_number % inodes_per_blk;
    
    uint8_t *buf;
    int result = cache_get_block(mnt->cache, mnt->inode_block_start + block_index * KTFS_BLKSZ, (void**)&buf);
    if(result != 0) {
        return result;
    }

    memcpy(buf + offset * KTFS_INOSZ, ino, KTFS_INOSZ);

    cache_release_block(mnt->cache, buf, 1);
    return 0;
}
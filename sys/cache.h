/*! @file cache.h‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‍‌‌‌​‌‍‌⁠​⁠⁠‌
    @brief Block cache for a storage device.
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#ifndef _CACHE_H_
#define _CACHE_H_

#include <stdint.h>
#include <stddef.h>

#define CACHE_BLKSZ 512UL  // size of cache block
#define CACHE_BLK_NUM 64

struct storage;  // external
struct cache;    // opaque decl.

extern int create_cache(struct storage* sto, struct cache** cptr);
extern int cache_get_block(struct cache* cache, unsigned long long pos, void** pptr);
extern int cache_release_block(struct cache* cache, void* pblk, int dirty);
extern int cache_flush(struct cache* cache);

// extern int get_cache_cap(struct cache* c);
// extern int lru_correct(struct cache* c);
// extern int cache_unit_at_head(struct cache* c, const uint8_t* expected_data);
// extern int verify_cache_block_at_head(struct cache* c, unsigned long long expected_pos);
// extern int verify_cache_block_at_tail(struct cache* c, unsigned long long expected_pos);
// extern int verify_cache_block_order(struct cache* c, unsigned long long* expected_order, size_t num_blocks);
// extern int verify_cache_list_contains(struct cache* c, unsigned long long* positions, size_t num_positions);
// extern int verify_cache_list_not_contains(struct cache* c, unsigned long long pos);

#endif  // _CACHE_H_

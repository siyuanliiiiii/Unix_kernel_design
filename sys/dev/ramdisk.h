/*! @file ramdisk.h‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‍‌‌‌​‌‍‌⁠​⁠⁠‌
    @brief Memory-backed storage interface
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#ifndef _RAMDISK_H_
#define _RAMDISK_H_

#include <stddef.h>

struct storage;  // forward declaration

// EXPORTED FUNCTION DECLARATIONS
//

extern void ramdisk_attach();
extern size_t get_ramdisk_start(struct storage *sto);
extern size_t get_ramdisk_size(struct storage *sto);

#endif  // _RAMDISK_H_
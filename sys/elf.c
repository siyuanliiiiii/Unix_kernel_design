/*! @file elf.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‍‌‌‌​‌‍‌⁠​⁠⁠‌
    @brief ELF file loader
    @copyright Copyright (c) 2024-2025 University of Illinois
    @license SPDX-License-identifier: NCSA

*/

#ifdef ELF_TRACE
#define TRACE
#endif

#ifdef ELF_DEBUG
#define DEBUG
#endif

#include "elf.h"

#include <stdint.h>

#include "conf.h"
#include "error.h"
#include "memory.h"
#include "misc.h"
#include "string.h"
#include "uio.h"

// Offsets into e_ident

#define EI_CLASS 4
#define EI_DATA 5
#define EI_VERSION 6
#define EI_OSABI 7
#define EI_ABIVERSION 8
#define EI_PAD 9

// ELF header e_ident[EI_CLASS] values

#define ELFCLASSNONE 0
#define ELFCLASS32 1
#define ELFCLASS64 2

// ELF header e_ident[EI_DATA] values

#define ELFDATANONE 0
#define ELFDATA2LSB 1
#define ELFDATA2MSB 2

// ELF header e_ident[EI_VERSION] values

#define EV_NONE 0
#define EV_CURRENT 1
#define USER_START_VMA 0x0C0000000UL
#define USER_END_VMA 0x100000000UL

// ELF header e_type values

enum elf_et { ET_NONE = 0, ET_REL, ET_EXEC, ET_DYN, ET_CORE };

/*! @struct elf64_ehdr
    @brief ELF header struct
*/
struct elf64_ehdr {
    unsigned char e_ident[16]; //判断这是 ELF 文件（魔数）
    uint16_t e_type; //文件类型
    uint16_t e_machine; // CPU 架构（RISC-V）
    uint32_t e_version; 
    uint64_t e_entry;
    uint64_t e_phoff; 
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
};

/*! @enum elf_pt
    @brief Program header p_type values
*/
enum elf_pt { PT_NULL = 0, PT_LOAD, PT_DYNAMIC, PT_INTERP, PT_NOTE, PT_SHLIB, PT_PHDR, PT_TLS };

// Program header p_flags bits

#define PF_X 0x1
#define PF_W 0x2
#define PF_R 0x4

/*! @struct elf64_phdr
    @brief Program header struct
*/
struct elf64_phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
};

// ELF header e_machine values (short list)

#define EM_RISCV 243

/**
 * \brief Validates and loads an ELF file into memory.
 *
 * This function validates an ELF file, then loads its contents into memory,
 * returning the start of the entry point through \p eptr.
 *
 * The loader processes only program header entries of type `PT_LOAD`. The layouts
 * of structures and magic values can be found in the Linux ELF header file
 * `<uapi/linux/elf.h>`
 * The implementation should ensure that all loaded sections of the program are
 * mapped within the memory range `0x80100000` to `0x81000000`.
 *
 * Let's do some reading! The following documentation will be very helpful!
 * [Helpful doc](https://linux.die.net/man/5/elf)
 * Good luck!
 * [Educational video](https://www.youtube.com/watch?v=dQw4w9WgXcQ)
 *
 * \param[in]  uio  Pointer to an user I/O corresponding to the ELF file.
 * \param[out] eptr   Double pointer used to return the ELF file's entry point.
 *
 * \return 0 on success, or a negative error code on failure.
 */
int elf_load(struct uio* uio, void (**eptr)(void))
{
    if (!uio || !eptr) return -EINVAL;
    unsigned long long pos0 = 0;
    if (uio_cntl(uio, FCNTL_SETPOS, &pos0) < 0) return -EIO;

    struct elf64_ehdr eh;
    if (uio_read(uio, &eh, sizeof(eh)) != sizeof(eh))
        return -EIO;

    if (!(eh.e_ident[0] == 0x7F && eh.e_ident[1] == 'E' && eh.e_ident[2] == 'L' && eh.e_ident[3] == 'F'))
        return -EINVAL;

    // --- Load each LOAD segment ---
    for (int i = 0; i < eh.e_phnum; i++) {

        // Load program header i
        unsigned long long phoff = (unsigned long long)eh.e_phoff + (unsigned long long)i * (unsigned long long)eh.e_phentsize;

        if (uio_cntl(uio, FCNTL_SETPOS, &phoff) < 0)
            return -EIO;

        struct elf64_phdr ph;
        if (uio_read(uio, &ph, sizeof(ph)) != sizeof(ph))
            return -EIO;

        if (ph.p_type != PT_LOAD)
            continue;

        if (ph.p_filesz > ph.p_memsz)
            return -EINVAL;

        if (ph.p_align > 1) {
            if ((ph.p_vaddr % ph.p_align) != (ph.p_offset % ph.p_align))
                return -EINVAL;
        }

        uintptr_t start = ROUND_DOWN(ph.p_vaddr, PAGE_SIZE);
        uintptr_t end= ROUND_UP(ph.p_vaddr + ph.p_memsz, PAGE_SIZE);
        size_t size = end - start;
        if (start < UMEM_START_VMA || end > UMEM_END_VMA)
            return -EINVAL;

        if (alloc_and_map_range(start, size, PTE_U | PTE_R | PTE_W) == NULL)
            return -EINVAL;

        if (ph.p_filesz > 0) {
            if (uio_cntl(uio, FCNTL_SETPOS, &ph.p_offset) < 0)
                return -EIO;

            uint8_t* dst = (uint8_t*)(uintptr_t)ph.p_vaddr;
            uint64_t remain = ph.p_filesz;

            while (remain > 0) {
                size_t chunk = (remain > PAGE_SIZE) ? PAGE_SIZE : remain;

                if (uio_read(uio, dst, chunk) != (long)chunk)
                    return -EIO;

                dst += chunk;
                remain -= chunk;
            }
        }

        if (ph.p_memsz > ph.p_filesz) {
            uint8_t* zb = (uint8_t*)(uintptr_t)(ph.p_vaddr + ph.p_filesz);
            uint64_t zlen = ph.p_memsz - ph.p_filesz;

            memset(zb, 0, zlen);
        }

        uint64_t final_flags = PTE_U | PTE_V;
        if (ph.p_flags & PF_R) final_flags |= PTE_R;
        if (ph.p_flags & PF_W) final_flags |= PTE_W;
        if (ph.p_flags & PF_X) final_flags |= PTE_X;

        set_range_flags((void*)start, size, final_flags);
    }

    *eptr = (void (*)(void))(uintptr_t)eh.e_entry;
    return 0;
}



// int elf_load(struct uio* uio, void (**eptr)(void)) { //指向函数指针的指针
//     // FIX ME
//     // eptr 用来输出 entry point
//     if (!uio || !eptr) return -EINVAL;
//     unsigned long long pos0 = 0;
//     if (uio_cntl(uio, FCNTL_SETPOS, &pos0) < 0) return -EIO;

//     struct elf64_ehdr eh;
//     if (uio_read(uio, &eh, sizeof(eh)) != (long)sizeof(eh)) return -EIO;
//     if (!(eh.e_ident[0]==0x7F && eh.e_ident[1]=='E' && eh.e_ident[2]=='L' && eh.e_ident[3]=='F')) return -EINVAL;

//     for (int i = 0; i < eh.e_phnum; i++) {
//         unsigned long long phoff = (unsigned long long)eh.e_phoff + (unsigned long long)i * (unsigned long long)eh.e_phentsize;
//         if (uio_cntl(uio, FCNTL_SETPOS, &phoff) < 0) return -EIO;
//         struct elf64_phdr ph;
//         if (uio_read(uio, &ph, sizeof(ph)) != (long)sizeof(ph))  return -EIO;
        
//         if (ph.p_type != PT_LOAD) continue;
//         if (ph.p_filesz > ph.p_memsz) return -EINVAL;
        

//         uintptr_t start = ROUND_DOWN(ph.p_vaddr,PAGE_SIZE);
//         uintptr_t end = ROUND_UP(ph.p_vaddr + ph.p_memsz, PAGE_SIZE);
//         size_t size = end - start;

//         if (alloc_and_map_range(start, size, PTE_U | PTE_R | PTE_W) == NULL) return -EINVAL;

//         if (ph.p_filesz > 0){
//             if (uio_cntl(uio, FCNTL_SETPOS, &ph.p_offset) < 0) return -EIO;
//             uint64_t remaining = ph.p_filesz;
//             uint8_t *dst = (uint8_t *)(uintptr_t)ph.p_vaddr;
//             while (remaining > 0) {
//                 unsigned long chunk = (remaining > PAGE_SIZE) ? PAGE_SIZE : (unsigned long)remaining;
//                 if (uio_read(uio, dst, chunk) != (long)chunk) return -EIO;
//                 dst += chunk;
//                 remaining -= chunk;
//             }
//         }

//         if (ph.p_memsz > ph.p_filesz){
//             uint8_t *zb = (uint8_t *)(uintptr_t)(ph.p_vaddr + ph.p_filesz);
//             uint64_t zlen = ph.p_memsz - ph.p_filesz;
//             while (zlen > 0) {
//                 unsigned long chunk = (zlen > PAGE_SIZE) ? PAGE_SIZE : (unsigned long)zlen;
//                 memset(zb, 0, chunk);
//                 zb += chunk;
//                 zlen -= chunk;
//             }
//         }
//         // Set final permissions according to ELF flags
//         uint64_t final_flags = PTE_U;
//         if (ph.p_flags & PF_R) final_flags |= PTE_R;
//         if (ph.p_flags & PF_W) final_flags |= PTE_W;
//         if (ph.p_flags & PF_X) final_flags |= PTE_X;
//         set_range_flags((void*)start, size, final_flags);
//     }
//     __sync_synchronize();
//     *eptr = (void (*)(void))(uintptr_t)eh.e_entry;
//     __sync_synchronize();
//     return 0;
// }
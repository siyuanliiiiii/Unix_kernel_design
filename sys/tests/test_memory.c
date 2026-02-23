// test_memory.c - Memory management unit tests
//
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//
// This file contains unit tests for memory management functionality:
// - Physical page allocation/freeing
// - Virtual memory mapping
// - Memory space management
// - Page fault handling

#include "test_memory.h"

// System headers
#include "conf.h"
#include "error.h"
#include "string.h"
#include "heap.h"
#include "console.h"
#include "intr.h"
#include "thread.h"
#include "process.h"
#include "memory.h"

// Test helper macros
#define TEST_ASSERT(condition, msg) \
    do { \
        if (!(condition)) { \
            kprintf("  [FAIL] %s\n", msg); \
            return; \
        } \
    } while(0)

#define TEST_PASS(msg) kprintf("  [PASS] %s\n", msg)

// Test function declarations
static void test_phys_page_allocation(void);
static void test_phys_page_freeing(void);
static void test_phys_page_count(void);
static void test_map_page(void);
static void test_map_range(void);
static void test_alloc_and_map_range(void);
static void test_set_range_flags(void);
static void test_unmap_and_free_range(void);
static void test_validate_vptr(void);
static void test_validate_vstr(void);
static void test_memory_space_management(void);
static void test_clone_active_mspace(void);
static void test_reset_active_mspace(void);
static void test_discard_active_mspace(void);
static void test_handle_umode_page_fault(void);

void test_memory(void) {
    kprintf("\n=== Starting Memory Tests ===\n\n");

    // Test physical page management
    test_phys_page_allocation();
    test_phys_page_freeing();
    test_phys_page_count();

    // Test virtual memory mapping
    test_map_page();
    test_map_range();
    test_alloc_and_map_range();
    test_set_range_flags();
    test_unmap_and_free_range();

    // Test validation functions
    test_validate_vptr();
    test_validate_vstr();

    // Test memory space management
    test_memory_space_management();
    test_clone_active_mspace();
    test_reset_active_mspace();
    test_discard_active_mspace();

    // Test page fault handling
    test_handle_umode_page_fault();

    kprintf("\n=== Memory Tests Completed ===\n\n");
}

/**
 * @brief Test physical page allocation
 */
static void test_phys_page_allocation(void) {
    kprintf("\n--- Test: Physical Page Allocation ---\n");

    // Test 1: Allocate single page
    kprintf("Test 1: Allocate single page...\n");
    void *page1 = alloc_phys_page();
    TEST_ASSERT(page1 != NULL, "alloc_phys_page() returned NULL");
    TEST_ASSERT((uintptr_t)page1 % PAGE_SIZE == 0, "Page not aligned");
    TEST_PASS("Single page allocated successfully");

    // Test 2: Allocate multiple pages
    kprintf("Test 2: Allocate multiple pages...\n");
    void *pages = alloc_phys_pages(5);
    TEST_ASSERT(pages != NULL, "alloc_phys_pages(5) returned NULL");
    TEST_ASSERT((uintptr_t)pages % PAGE_SIZE == 0, "Pages not aligned");
    TEST_PASS("Multiple pages allocated successfully");

    // Test 3: Verify pages are zeroed
    kprintf("Test 3: Verify pages are zeroed...\n");
    uint8_t *check = (uint8_t *)page1;
    int all_zero = 1;
    for (int i = 0; i < PAGE_SIZE; i++) {
        if (check[i] != 0) {
            all_zero = 0;
            break;
        }
    }
    TEST_ASSERT(all_zero, "Page not zeroed");
    TEST_PASS("Pages are properly zeroed");

    // Test 4: Allocate zero pages (edge case)
    kprintf("Test 4: Allocate zero pages (edge case)...\n");
    void *zero_pages = alloc_phys_pages(0);
    // This might return NULL or handle gracefully
    kprintf("  [INFO] alloc_phys_pages(0) returned %p\n", zero_pages);
    TEST_PASS("Zero pages allocation handled");

    // Cleanup
    free_phys_page(page1);
    free_phys_pages(pages, 5);
}

/**
 * @brief Test physical page freeing
 */
static void test_phys_page_freeing(void) {
    kprintf("\n--- Test: Physical Page Freeing ---\n");

    // Test 1: Free single page
    kprintf("Test 1: Free single page...\n");
    void *page1 = alloc_phys_page();
    TEST_ASSERT(page1 != NULL, "Failed to allocate page for freeing test");
    unsigned long count_before = free_phys_page_count();
    free_phys_page(page1);
    unsigned long count_after = free_phys_page_count();
    TEST_ASSERT(count_after == count_before + 1, "Page count not increased after free");
    TEST_PASS("Single page freed successfully");

    // Test 2: Free multiple pages
    kprintf("Test 2: Free multiple pages...\n");
    void *pages = alloc_phys_pages(3);
    TEST_ASSERT(pages != NULL, "Failed to allocate pages for freeing test");
    count_before = free_phys_page_count();
    free_phys_pages(pages, 3);
    count_after = free_phys_page_count();
    TEST_ASSERT(count_after == count_before + 3, "Page count not increased correctly");
    TEST_PASS("Multiple pages freed successfully");

    // Test 3: Allocate and free in sequence
    kprintf("Test 3: Allocate and free in sequence...\n");
    void *p1 = alloc_phys_page();
    void *p2 = alloc_phys_page();
    void *p3 = alloc_phys_page();
    TEST_ASSERT(p1 != NULL && p2 != NULL && p3 != NULL, "Failed to allocate pages");
    free_phys_page(p2);
    free_phys_page(p1);
    free_phys_page(p3);
    TEST_PASS("Sequential allocate/free works correctly");
}

/**
 * @brief Test free page count
 */
static void test_phys_page_count(void) {
    kprintf("\n--- Test: Free Physical Page Count ---\n");

    // Test 1: Get initial count
    kprintf("Test 1: Get initial free page count...\n");
    unsigned long initial_count = free_phys_page_count();
    kprintf("  [INFO] Initial free page count: %lu\n", initial_count);
    TEST_ASSERT(initial_count > 0, "No free pages available");
    TEST_PASS("Free page count retrieved");

    // Test 2: Count decreases after allocation
    kprintf("Test 2: Count decreases after allocation...\n");
    void *page = alloc_phys_page();
    TEST_ASSERT(page != NULL, "Failed to allocate page");
    unsigned long count_after_alloc = free_phys_page_count();
    TEST_ASSERT(count_after_alloc == initial_count - 1, "Count not decreased after allocation");
    TEST_PASS("Count correctly decreased");

    // Test 3: Count increases after free
    kprintf("Test 3: Count increases after free...\n");
    free_phys_page(page);
    unsigned long count_after_free = free_phys_page_count();
    TEST_ASSERT(count_after_free == initial_count, "Count not restored after free");
    TEST_PASS("Count correctly increased");
}

/**
 * @brief Test single page mapping
 */
static void test_map_page(void) {
    kprintf("\n--- Test: Map Page ---\n");

    // Test 1: Map a single page in user space
    kprintf("Test 1: Map single page in user space...\n");
    void *phys_page = alloc_phys_page();
    TEST_ASSERT(phys_page != NULL, "Failed to allocate physical page");
    
    uintptr_t vaddr = UMEM_START_VMA;
    void *mapped = map_page(vaddr, phys_page, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped != NULL, "map_page() returned NULL");
    TEST_ASSERT((uintptr_t)mapped == vaddr, "Mapped address mismatch");
    TEST_PASS("Single page mapped successfully");

    // Test 2: Verify mapping is accessible
    kprintf("Test 2: Verify mapped page is accessible...\n");
    int result = validate_vptr((void *)vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result == 0, "Mapped page validation failed");
    TEST_PASS("Mapped page is accessible");

    // Test 3: Write to mapped page
    kprintf("Test 3: Write to mapped page...\n");
    volatile uint32_t *test_ptr = (volatile uint32_t *)vaddr;
    *test_ptr = 0xDEADBEEF;
    TEST_ASSERT(*test_ptr == 0xDEADBEEF, "Write to mapped page failed");
    TEST_PASS("Write to mapped page successful");

    // Cleanup
    unmap_and_free_range((void *)vaddr, PAGE_SIZE);
}

/**
 * @brief Test range mapping
 */
static void test_map_range(void) {
    kprintf("\n--- Test: Map Range ---\n");

    // Test 1: Map a range of pages
    kprintf("Test 1: Map range of pages...\n");
    size_t num_pages = 3;
    size_t range_size = num_pages * PAGE_SIZE;
    void *phys_pages = alloc_phys_pages(num_pages);
    TEST_ASSERT(phys_pages != NULL, "Failed to allocate physical pages");
    
    uintptr_t vaddr = UMEM_START_VMA;
    void *mapped = map_range(vaddr, range_size, phys_pages, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped != NULL, "map_range() returned NULL");
    TEST_ASSERT((uintptr_t)mapped == vaddr, "Mapped address mismatch");
    TEST_PASS("Range mapped successfully");

    // Test 2: Verify all pages in range are mapped
    kprintf("Test 2: Verify all pages in range are mapped...\n");
    for (size_t i = 0; i < num_pages; i++) {
        int result = validate_vptr((void *)(vaddr + i * PAGE_SIZE), PAGE_SIZE, PTE_R | PTE_W | PTE_U);
        TEST_ASSERT(result == 0, "Page in range not properly mapped");
    }
    TEST_PASS("All pages in range are mapped");

    // Test 3: Write to all pages in range
    kprintf("Test 3: Write to all pages in range...\n");
    for (size_t i = 0; i < num_pages; i++) {
        volatile uint32_t *ptr = (volatile uint32_t *)(vaddr + i * PAGE_SIZE);
        *ptr = (uint32_t)(0x12345678 + i);
        TEST_ASSERT(*ptr == (uint32_t)(0x12345678 + i), "Write to page in range failed");
    }
    TEST_PASS("Write to all pages successful");

    // Cleanup
    unmap_and_free_range((void *)vaddr, range_size);
}

/**
 * @brief Test allocate and map range
 */
static void test_alloc_and_map_range(void) {
    kprintf("\n--- Test: Alloc and Map Range ---\n");

    // Test 1: Allocate and map a range
    kprintf("Test 1: Allocate and map range...\n");
    uintptr_t vaddr = UMEM_START_VMA;
    size_t size = 2 * PAGE_SIZE;
    void *mapped = alloc_and_map_range(vaddr, size, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped != NULL, "alloc_and_map_range() returned NULL");
    TEST_ASSERT((uintptr_t)mapped == vaddr, "Mapped address mismatch");
    TEST_PASS("Range allocated and mapped successfully");

    // Test 2: Verify mapping
    kprintf("Test 2: Verify allocated and mapped range...\n");
    int result = validate_vptr((void *)vaddr, size, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result == 0, "Allocated range validation failed");
    TEST_PASS("Allocated range is valid");

    // Test 3: Test with non-page-aligned size
    kprintf("Test 3: Test with non-page-aligned size...\n");
    uintptr_t vaddr2 = UMEM_START_VMA + 4 * PAGE_SIZE;
    size_t size2 = PAGE_SIZE + 100; // Should round up to 2 pages
    void *mapped2 = alloc_and_map_range(vaddr2, size2, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped2 != NULL, "alloc_and_map_range() with non-aligned size failed");
    // Should map 2 pages (rounded up)
    result = validate_vptr((void *)vaddr2, 2 * PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result == 0, "Non-aligned size range validation failed");
    TEST_PASS("Non-page-aligned size handled correctly");

    // Cleanup
    unmap_and_free_range((void *)vaddr, size);
    unmap_and_free_range((void *)vaddr2, size2);
}

/**
 * @brief Test set range flags
 */
static void test_set_range_flags(void) {
    kprintf("\n--- Test: Set Range Flags ---\n");

    // Test 1: Map page and change flags
    kprintf("Test 1: Map page and change flags...\n");
    void *phys_page = alloc_phys_page();
    TEST_ASSERT(phys_page != NULL, "Failed to allocate physical page");
    
    uintptr_t vaddr = UMEM_START_VMA;
    void *mapped = map_page(vaddr, phys_page, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped != NULL, "Failed to map page");

    // Change to read-only
    set_range_flags((void *)vaddr, PAGE_SIZE, PTE_R | PTE_U | PTE_V);
    int result = validate_vptr((void *)vaddr, PAGE_SIZE, PTE_R | PTE_U);
    TEST_ASSERT(result == 0, "Flag change validation failed");
    TEST_PASS("Flags changed successfully");

    // Test 2: Change flags for multiple pages
    kprintf("Test 2: Change flags for multiple pages...\n");
    uintptr_t vaddr2 = UMEM_START_VMA + PAGE_SIZE;
    void *mapped2 = alloc_and_map_range(vaddr2, 2 * PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped2 != NULL, "Failed to map range");
    
    set_range_flags((void *)vaddr2, 2 * PAGE_SIZE, PTE_R | PTE_X | PTE_U | PTE_V);
    result = validate_vptr((void *)vaddr2, 2 * PAGE_SIZE, PTE_R | PTE_X | PTE_U);
    TEST_ASSERT(result == 0, "Multi-page flag change validation failed");
    TEST_PASS("Multi-page flags changed successfully");

    // Cleanup
    unmap_and_free_range((void *)vaddr, PAGE_SIZE);
    unmap_and_free_range((void *)vaddr2, 2 * PAGE_SIZE);
}

/**
 * @brief Test unmap and free range
 */
static void test_unmap_and_free_range(void) {
    kprintf("\n--- Test: Unmap and Free Range ---\n");

    // Test 1: Map and then unmap
    kprintf("Test 1: Map and then unmap...\n");
    uintptr_t vaddr = UMEM_START_VMA;
    void *mapped = alloc_and_map_range(vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped != NULL, "Failed to map page");
    
    int result = validate_vptr((void *)vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result == 0, "Mapped page validation failed");
    
    unmap_and_free_range((void *)vaddr, PAGE_SIZE);
    
    // Page should no longer be valid
    result = validate_vptr((void *)vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result != 0, "Unmapped page still valid");
    TEST_PASS("Page unmapped and freed successfully");

    // Test 2: Unmap multiple pages
    kprintf("Test 2: Unmap multiple pages...\n");
    uintptr_t vaddr2 = UMEM_START_VMA;
    void *mapped2 = alloc_and_map_range(vaddr2, 3 * PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped2 != NULL, "Failed to map range");
    
    unmap_and_free_range((void *)vaddr2, 3 * PAGE_SIZE);
    
    result = validate_vptr((void *)vaddr2, 3 * PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result != 0, "Unmapped range still valid");
    TEST_PASS("Multiple pages unmapped and freed successfully");
}

/**
 * @brief Test validate virtual pointer
 */
static void test_validate_vptr(void) {
    kprintf("\n--- Test: Validate Virtual Pointer ---\n");

    // Test 1: Validate valid mapped pointer
    kprintf("Test 1: Validate valid mapped pointer...\n");
    uintptr_t vaddr = UMEM_START_VMA;
    void *mapped = alloc_and_map_range(vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped != NULL, "Failed to map page");
    
    int result = validate_vptr((void *)vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result == 0, "Valid pointer validation failed");
    TEST_PASS("Valid pointer validated successfully");

    // Test 2: Validate unmapped pointer (should fail)
    kprintf("Test 2: Validate unmapped pointer (should fail)...\n");
    uintptr_t unmapped_addr = UMEM_START_VMA + 10 * PAGE_SIZE;
    result = validate_vptr((void *)unmapped_addr, PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result != 0, "Unmapped pointer validation should fail");
    TEST_PASS("Unmapped pointer correctly rejected");

    // Test 3: Validate pointer with wrong flags (should fail)
    kprintf("Test 3: Validate pointer with wrong flags (should fail)...\n");
    // Map with R|W, but validate with R|X
    uintptr_t vaddr2 = UMEM_START_VMA + PAGE_SIZE;
    void *mapped2 = alloc_and_map_range(vaddr2, PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped2 != NULL, "Failed to map page");
    
    result = validate_vptr((void *)vaddr2, PAGE_SIZE, PTE_R | PTE_X | PTE_U);
    TEST_ASSERT(result != 0, "Wrong flags validation should fail");
    TEST_PASS("Wrong flags correctly rejected");

    // Test 4: Validate pointer outside user space (should fail)
    kprintf("Test 4: Validate pointer outside user space (should fail)...\n");
    result = validate_vptr((void *)0x1000, PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result != 0, "Pointer outside user space should be rejected");
    TEST_PASS("Pointer outside user space correctly rejected");

    // Cleanup
    unmap_and_free_range((void *)vaddr, PAGE_SIZE);
    unmap_and_free_range((void *)vaddr2, PAGE_SIZE);
}

/**
 * @brief Test validate virtual string
 */
static void test_validate_vstr(void) {
    kprintf("\n--- Test: Validate Virtual String ---\n");

    // Test 1: Validate valid string
    kprintf("Test 1: Validate valid string...\n");
    uintptr_t vaddr = UMEM_START_VMA;
    void *mapped = alloc_and_map_range(vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped != NULL, "Failed to map page");
    
    // Write a string to the mapped page
    char *str = (char *)vaddr;
    const char *test_str = "Hello, World!";
    memcpy(str, test_str, strlen(test_str) + 1);
    
    int result = validate_vstr(str, PTE_R | PTE_U);
    TEST_ASSERT(result == 0, "Valid string validation failed");
    TEST_PASS("Valid string validated successfully");

    // Test 2: Validate string spanning multiple pages
    kprintf("Test 2: Validate string spanning multiple pages...\n");
    uintptr_t vaddr2 = UMEM_START_VMA + PAGE_SIZE;
    void *mapped2 = alloc_and_map_range(vaddr2, 2 * PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped2 != NULL, "Failed to map range");
    
    // Create a string that spans two pages
    char *str2 = (char *)vaddr2;
    size_t offset = PAGE_SIZE - 10;
    const char *long_str = "This is a long string that spans multiple pages";
    memcpy(str2 + offset, long_str, strlen(long_str) + 1);
    
    result = validate_vstr(str2 + offset, PTE_R | PTE_U);
    TEST_ASSERT(result == 0, "Multi-page string validation failed");
    TEST_PASS("Multi-page string validated successfully");

    // Test 3: Validate string with wrong flags (should fail)
    kprintf("Test 3: Validate string with wrong flags (should fail)...\n");
    uintptr_t vaddr3 = UMEM_START_VMA + 3 * PAGE_SIZE;
    // First map page with R|W flags to write data
    void *mapped3 = alloc_and_map_range(vaddr3, PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped3 != NULL, "Failed to map page");
    
    char *str3 = (char *)vaddr3;
    const char *test_str3 = "Test string";
    memcpy(str3, test_str3, strlen(test_str3) + 1);
    
    // Now change flags to read-only (remove W flag)
    set_range_flags((void *)vaddr3, PAGE_SIZE, PTE_R | PTE_U | PTE_V);
    
    // Validate with wrong flags (expecting R|W but only R is set)
    result = validate_vstr(str3, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result != 0, "String with wrong flags validation should fail");
    TEST_PASS("String with wrong flags correctly rejected");
    
    // Cleanup
    unmap_and_free_range((void *)vaddr3, PAGE_SIZE);

    // Cleanup
    unmap_and_free_range((void *)vaddr, PAGE_SIZE);
    unmap_and_free_range((void *)vaddr2, 2 * PAGE_SIZE);
}

/**
 * @brief Test memory space management
 */
static void test_memory_space_management(void) {
    kprintf("\n--- Test: Memory Space Management ---\n");

    // Test 1: Get active memory space
    kprintf("Test 1: Get active memory space...\n");
    mtag_t current_mtag = active_mspace();
    TEST_ASSERT(current_mtag != 0, "active_mspace() returned 0");
    kprintf("  [INFO] Current memory space tag: 0x%lx\n", current_mtag);
    TEST_PASS("Active memory space retrieved");

    // Test 2: Switch memory space
    kprintf("Test 2: Switch memory space...\n");
    // Save the current mtag (should be kernel's mtag after initialization)
    mtag_t kernel_mtag_saved = current_mtag;
    TEST_ASSERT(kernel_mtag_saved != 0, "kernel mtag not initialized");
    
    // Create a new memory space and switch to it
    mtag_t cloned_mtag = clone_active_mspace();
    TEST_ASSERT(cloned_mtag != 0, "Failed to clone memory space");
    
    mtag_t prev_mtag = switch_mspace(cloned_mtag);
    TEST_ASSERT(prev_mtag == current_mtag, "Previous mtag mismatch");
    
    mtag_t new_mtag = active_mspace();
    TEST_ASSERT(new_mtag == cloned_mtag, "Memory space not switched");
    
    // Switch back to kernel space
    mtag_t returned_mtag = switch_mspace(prev_mtag);
    TEST_ASSERT(returned_mtag == cloned_mtag, "Returned mtag mismatch");
    
    // Discard the cloned space
    discard_active_mspace();
    TEST_PASS("Memory space switched successfully");
}

/**
 * @brief Test clone active memory space
 */
static void test_clone_active_mspace(void) {
    kprintf("\n--- Test: Clone Active Memory Space ---\n");

    // Test 1: Clone empty memory space
    kprintf("Test 1: Clone empty memory space...\n");
    mtag_t original_mtag = active_mspace();
    mtag_t cloned_mtag = clone_active_mspace();
    TEST_ASSERT(cloned_mtag != 0, "clone_active_mspace() returned 0");
    TEST_ASSERT(cloned_mtag != original_mtag, "Cloned mtag same as original");
    TEST_PASS("Empty memory space cloned successfully");

    // Test 2: Clone memory space with mappings
    kprintf("Test 2: Clone memory space with mappings...\n");
    // Switch to cloned space and add a mapping
    mtag_t prev_mtag = switch_mspace(cloned_mtag);
    uintptr_t vaddr = UMEM_START_VMA;
    void *mapped = alloc_and_map_range(vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped != NULL, "Failed to map page in cloned space");
    
    // Clone again
    mtag_t cloned2_mtag = clone_active_mspace();
    TEST_ASSERT(cloned2_mtag != 0, "Second clone failed");
    
    // Switch to second clone and verify mapping exists
    switch_mspace(cloned2_mtag);
    int result = validate_vptr((void *)vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result == 0, "Mapping not present in cloned space");
    TEST_PASS("Memory space with mappings cloned successfully");

    // Cleanup
    unmap_and_free_range((void *)vaddr, PAGE_SIZE);
    switch_mspace(prev_mtag);
    discard_active_mspace(); // Discard cloned2_mtag
    switch_mspace(original_mtag);
    discard_active_mspace(); // Discard cloned_mtag
}

/**
 * @brief Test reset active memory space
 */
static void test_reset_active_mspace(void) {
    kprintf("\n--- Test: Reset Active Memory Space ---\n");

    // Test 1: Reset memory space with mappings
    kprintf("Test 1: Reset memory space with mappings...\n");
    mtag_t original_mtag = active_mspace();
    
    // Create a cloned space and add mappings
    mtag_t cloned_mtag = clone_active_mspace();
    switch_mspace(cloned_mtag);
    
    uintptr_t vaddr = UMEM_START_VMA;
    void *mapped = alloc_and_map_range(vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped != NULL, "Failed to map page");
    
    // Verify mapping exists
    int result = validate_vptr((void *)vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result == 0, "Mapping not present");
    
    // Reset the space
    reset_active_mspace();
    
    // Verify mapping is gone
    result = validate_vptr((void *)vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result != 0, "Mapping still present after reset");
    TEST_PASS("Memory space reset successfully");

    // Cleanup
    switch_mspace(original_mtag);
    discard_active_mspace(); // Discard cloned_mtag
}

/**
 * @brief Test discard active memory space
 */
static void test_discard_active_mspace(void) {
    kprintf("\n--- Test: Discard Active Memory Space ---\n");

    // Test 1: Discard memory space with mappings
    kprintf("Test 1: Discard memory space with mappings...\n");
    mtag_t original_mtag = active_mspace();
    
    // Create a cloned space and add mappings
    mtag_t cloned_mtag = clone_active_mspace();
    switch_mspace(cloned_mtag);
    
    uintptr_t vaddr = UMEM_START_VMA;
    void *mapped = alloc_and_map_range(vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U | PTE_V);
    TEST_ASSERT(mapped != NULL, "Failed to map page");
    
    // Discard and switch back to main
    mtag_t returned_mtag = discard_active_mspace();
    TEST_ASSERT(returned_mtag == original_mtag, "Returned mtag mismatch");
    
    mtag_t current_mtag = active_mspace();
    TEST_ASSERT(current_mtag == original_mtag, "Not switched back to original");
    TEST_PASS("Memory space discarded successfully");
}

/**
 * @brief Test handle user mode page fault
 */
static void test_handle_umode_page_fault(void) {
    kprintf("\n--- Test: Handle User Mode Page Fault ---\n");

    // Test 1: Handle page fault in user space
    kprintf("Test 1: Handle page fault in user space...\n");
    struct trap_frame dummy_tfr = {0};
    uintptr_t vaddr = UMEM_START_VMA;
    
    // Page should not be mapped initially
    int result = validate_vptr((void *)vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_U);
    TEST_ASSERT(result != 0, "Page should not be mapped initially");
    
    // Handle page fault
    int handled = handle_umode_page_fault(&dummy_tfr, vaddr);
    TEST_ASSERT(handled == 1, "Page fault not handled");
    
    // Verify page is now mapped
    result = validate_vptr((void *)vaddr, PAGE_SIZE, PTE_R | PTE_W | PTE_X | PTE_U);
    TEST_ASSERT(result == 0, "Page not mapped after fault handling");
    TEST_PASS("User mode page fault handled successfully");

    // Cleanup first test
    unmap_and_free_range((void *)vaddr, PAGE_SIZE);

    // Test 2: Handle page fault at page boundary
    kprintf("Test 2: Handle page fault at page boundary...\n");
    uintptr_t vaddr2 = UMEM_START_VMA + PAGE_SIZE;
    int handled2 = handle_umode_page_fault(&dummy_tfr, vaddr2);
    TEST_ASSERT(handled2 == 1, "Page fault at boundary not handled");
    result = validate_vptr((void *)vaddr2, PAGE_SIZE, PTE_R | PTE_W | PTE_X | PTE_U);
    TEST_ASSERT(result == 0, "Page at boundary not mapped after fault handling");
    TEST_PASS("Page fault at boundary handled successfully");

    // Cleanup
    unmap_and_free_range((void *)vaddr2, PAGE_SIZE);
}

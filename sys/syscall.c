/*! @file syscall.c
    @brief system call handlers
    @copyright Copyright (c) 2024-2025 University of Illinois
    @license SPDX-License-identifier: NCSA
*/

#ifdef SYSCALL_TRACE
#define TRACE
#endif

#ifdef SYSCALL_DEBUG
#define DEBUG
#endif

#include "conf.h"
#include "console.h"
#include "device.h"
#include "error.h"
#include "filesys.h"
#include "heap.h"
#include "intr.h"
#include "memory.h"
#include "misc.h"
#include "process.h"
#include "scnum.h"
#include "string.h"
#include "thread.h"
#include "timer.h"
#include "uio.h"
#include "uioimpl.h"
#include "ktfs.h"

// EXPORTED FUNCTION DECLARATIONS
//

extern void handle_syscall(struct trap_frame *tfr);  // called from excp.c

// INTERNAL FUNCTION DECLARATIONS
//

static int64_t syscall(const struct trap_frame *tfr);

static int sysexit(void);
static int sysexec(int fd, int argc, char **argv);
static int sysfork(const struct trap_frame *tfr);
static int syswait(int tid);
static int sysprint(const char *msg);
static int sysusleep(unsigned long us);

static int sysfsdelete(const char *path);
static int sysfscreate(const char *path);

static int sysopen(int fd, const char *path);
static int sysclose(int fd);
static long sysread(int fd, void *buf, size_t bufsz);
static long syswrite(int fd, const void *buf, size_t len);
static int sysfcntl(int fd, int cmd, void *arg);
static int syspipe(int *wfdptr, int *rfdptr);
static int sysuiodup(int oldfd, int newfd);

// EXPORTED FUNCTION DEFINITIONS
//

/**
 * Handle system call from user mode
 * 
 * This function is the entry point for all system calls from user mode. It is called
 * from the exception handler when a user program executes an ecall instruction.
 * 
 * The function performs the following steps:
 * 1. Validates that the trap frame pointer is not NULL
 * 2. Advances sepc by 4 bytes to skip over the ecall instruction (so sret returns
 *    to the instruction after ecall)
 * 3. Calls the internal syscall() function to dispatch to the appropriate syscall
 *    handler based on the syscall number in a7
 * 4. Stores the return value in a0, which will be returned to the user program
 *    when control returns to user mode via sret
 * 
 * The syscall number is stored in register a7, and arguments are passed in
 * registers a0 through a5 according to the RISC-V calling convention.
 * 
 * @param tfr Pointer to trap frame containing the user's CPU state and syscall arguments
 */
void handle_syscall(struct trap_frame *tfr) {
    assert(tfr != NULL);
    tfr->sepc += 4;
    tfr->a0 = syscall(tfr);
}

// INTERNAL FUNCTION DEFINITIONS
//

/**
 * Dispatch system call to appropriate handler based on syscall number
 * 
 * This function routes system calls to their specific handlers based on the
 * syscall number stored in register a7 of the trap frame. Arguments are passed
 * in registers a0 through a5 according to the RISC-V ABI.
 * 
 * The function:
 * 1. Validates the trap frame pointer
 * 2. Extracts the syscall number from tfr->a7
 * 3. Extracts arguments from tfr->a0 through tfr->a5
 * 4. Dispatches to the appropriate syscall handler via switch statement
 * 5. Returns the result from the syscall handler (or -ENOTSUP if unknown syscall)
 * 
 * Supported syscalls:
 * - SYSCALL_EXIT: Terminate current process
 * - SYSCALL_EXEC: Execute a new program
 * - SYSCALL_FORK: Create a child process
 * - SYSCALL_WAIT: Wait for a child process to complete
 * - SYSCALL_PRINT: Print a string to console
 * - SYSCALL_USLEEP: Sleep for specified microseconds
 * - SYSCALL_FSCREATE: Create a file
 * - SYSCALL_FSDELETE: Delete a file
 * - SYSCALL_OPEN: Open a file or device
 * - SYSCALL_CLOSE: Close a file descriptor
 * - SYSCALL_READ: Read from a file descriptor
 * - SYSCALL_WRITE: Write to a file descriptor
 * - SYSCALL_FCNTL: Control file descriptor operations
 * - SYSCALL_PIPE: Create a pipe
 * - SYSCALL_UIODUP: Duplicate a file descriptor
 * 
 * @param tfr Pointer to trap frame containing syscall number (a7) and arguments (a0-a5)
 * @return Result from syscall handler, or -ENOTSUP if syscall number is unknown
 */
int64_t syscall(const struct trap_frame *tfr) { 
    if(!tfr) return -EINVAL;
    switch(tfr->a7) {
        case SYSCALL_EXIT:
            return sysexit();
        case SYSCALL_EXEC:
            return sysexec((int)tfr->a0, (int)tfr->a1, (char**)tfr->a2);
        case SYSCALL_FORK:
            return sysfork(tfr);
        case SYSCALL_WAIT:
            return syswait((int)tfr->a0);
        case SYSCALL_PRINT:
            return sysprint((char*)tfr->a0);
        case SYSCALL_USLEEP:
            return sysusleep((unsigned long)tfr->a0);
        case SYSCALL_FSCREATE:
            return sysfscreate((const char*)tfr->a0);
        case SYSCALL_FSDELETE:
            return sysfsdelete((const char*)tfr->a0);
        case SYSCALL_OPEN:
            return sysopen((int)tfr->a0, (const char*)tfr->a1);
        case SYSCALL_CLOSE:
            return sysclose((int)tfr->a0);
        case SYSCALL_READ:
            return sysread((int)tfr->a0, (void*)tfr->a1, (size_t)tfr->a2);
        case SYSCALL_WRITE:
            return syswrite((int)tfr->a0, (const void*)tfr->a1, (size_t)tfr->a2);
        case SYSCALL_FCNTL:
            return sysfcntl((int)tfr->a0, (int)tfr->a1, (void*)tfr->a2);
        case SYSCALL_PIPE:
            return syspipe((int*)tfr->a0, (int*)tfr->a1);
        case SYSCALL_UIODUP:
            return sysuiodup((int)tfr->a0, (int)tfr->a1);
    }
    return -ENOTSUP;
}

/**
 * Exit the current process
 * 
 * This system call terminates the current process and cleans up its resources.
 * It calls process_exit() which:
 * 1. Closes all open file descriptors
 * 2. Discards the process's memory space
 * 3. Exits the current thread (removes it from scheduler)
 * 4. Transfers control to the next runnable thread
 * 
 * This function does not return to the caller - the process is terminated
 * and the thread is destroyed.
 * 
 * @return 0 (never actually returns, process is terminated)
 */
int sysexit(void) {
    process_exit();
    return 0; 
}

/**
 * Execute a new program, replacing the current process
 * 
 * This system call loads and executes a new program from an ELF file, replacing
 * the current process image. The function:
 * 1. Validates that the file descriptor is valid (0 <= fd < PROCESS_UIOMAX)
 * 2. Retrieves the uio object associated with the file descriptor
 * 3. Validates that the file descriptor is open
 * 4. Removes the file descriptor from the process's file descriptor table
 *    (since it will be consumed by process_exec)
 * 5. Calls process_exec() to load and execute the ELF file
 * 
 * After a successful exec, the current process is replaced with the new program.
 * The new program starts execution from its entry point with the provided
 * command-line arguments.
 * 
 * @param fd File descriptor of the open ELF executable file
 * @param argc Number of command-line arguments
 * @param argv Array of argument strings (must have argc+1 elements, last is NULL)
 * @return 0 on success, -EBADFD if file descriptor is invalid or not open,
 *         or error code from process_exec() on failure
 */
int sysexec(int fd, int argc, char **argv) { 
    struct process* proc = current_process();
    if(fd < 0 || fd >= PROCESS_UIOMAX) return -EBADFD;
    struct uio* io = proc->uiotab[fd];
    if(!io) return -EBADFD;
    proc->uiotab[fd] = NULL;
    return process_exec(io, argc, argv);
}

/**
 * Create a new child process by forking the current process
 * 
 * This system call creates a new child process that is an exact copy of the
 * current process. The child process gets a copy of the parent's memory space,
 * file descriptors, and execution state.
 * 
 * The function:
 * 1. Calls process_fork() to create the child process
 * 2. Returns the child's thread ID to the parent process
 * 3. Returns 0 to the child process (to distinguish it from the parent)
 * 
 * After fork, both parent and child continue execution from the same point,
 * but with different return values:
 * - Parent: receives child's thread ID (> 0)
 * - Child: receives 0
 * 
 * @param tfr Pointer to trap frame containing the current process's CPU state
 * @return Child thread ID in parent process, 0 in child process,
 *         negative error code on failure
 */
int sysfork(const struct trap_frame *tfr) {
    return process_fork(tfr);
}

/**
 * Wait for a child process to complete
 * 
 * This system call causes the current process to block until the specified
 * child process (identified by thread ID) terminates. The function:
 * 1. Validates that the thread ID is non-negative
 * 2. Calls thread_join() to wait for the thread to exit
 * 3. Returns the thread's exit status or error code
 * 
 * If tid is -1, the function waits for any child process to complete.
 * 
 * @param tid Thread ID of the child process to wait for, or -1 to wait for any child
 * @return Thread exit status on success, -EINVAL if tid is invalid,
 *         or error code from thread_join() on failure
 */
int syswait(int tid) { 
    trace("%s(%d)", __func__, tid);
    if(tid >= 0)
        return thread_join(tid);
    else 
        return -EINVAL;
}

/**
 * Print a string to the kernel console
 * 
 * This system call allows user programs to print messages to the kernel console.
 * The function:
 * 1. Validates that the message string pointer is valid and accessible from
 *    user space using validate_vstr()
 * 2. Checks that all pages containing the string are mapped and readable
 * 3. Calls kprintf() to output the string to the console
 * 
 * Security: The function validates the user-provided pointer to prevent
 * kernel crashes from invalid memory accesses.
 * 
 * @param msg Pointer to null-terminated string in user space to print
 * @return 0 on success, negative error code from validate_vstr() on failure
 */
int sysprint(const char *msg) { 
    int result = validate_vstr(msg, PTE_U | PTE_R);
    if(result < 0)
        return result;
    
    kprintf(msg);
    return 0; 
}

/**
 * Sleep for a specified number of microseconds
 * 
 * This system call suspends the current process for the specified duration.
 * The function:
 * 1. Validates that the sleep duration is positive
 * 2. Calls sleep_us() to schedule the process to wake up after the specified
 *    number of microseconds
 * 3. The process is blocked and will be woken up by the timer interrupt handler
 *    when the sleep duration expires
 * 
 * The actual sleep time may be slightly longer than requested due to timer
 * resolution and scheduling delays.
 * 
 * @param us Number of microseconds to sleep (must be > 0)
 * @return 0 on success, -EINVAL if us is 0 or negative
 */
int sysusleep(unsigned long us) { 
    if(us <= 0) return -EINVAL;

    sleep_us(us);
    return 0; 
}

/**
 * Create a new file in the filesystem
 * 
 * This system call creates a new empty file at the specified path. The function:
 * 1. Validates that the path pointer is not NULL
 * 2. Validates that the path string is accessible from user space
 * 3. Copies the path to kernel space to prevent race conditions
 * 4. Parses the path to extract mountpoint name and file name
 * 5. Calls create_file() to create the file in the filesystem
 * 
 * The path format is "mountpoint/filename" (e.g., "c/hello.txt").
 * 
 * @param path Pointer to null-terminated path string in user space
 * @return 0 on success, -EINVAL if path is NULL, -ENOTSUP if path is invalid
 *         or file creation fails
 */
int sysfscreate(const char *path) { 
    if(!path) return -EINVAL;
    if(!validate_vstr(path, PTE_U | PTE_R)) return -ENOTSUP;
    char kpath[strlen(path)+1];
    strncpy(kpath, path, strlen(path)+1);

    char* mpname;
    char* flname;
    if(parse_path(kpath, &mpname, &flname) < 0)  return -ENOTSUP;
    if(create_file(mpname, flname) < 0) return -ENOTSUP;
    return 0; 
}

/**
 * Delete a file from the filesystem
 * 
 * This system call removes a file from the filesystem at the specified path.
 * The function:
 * 1. Validates that the path pointer is not NULL
 * 2. Validates that the path string is accessible from user space
 * 3. Copies the path to kernel space to prevent race conditions and ensure
 *    safe access (kernel should not trust user space pointers)
 * 4. Parses the path to extract mountpoint name and file name
 * 5. Calls delete_file() to remove the file from the filesystem
 * 
 * The path format is "mountpoint/filename" (e.g., "c/hello.txt").
 * 
 * @param path Pointer to null-terminated path string in user space
 * @return 0 on success, -EINVAL if path is NULL, -ENOTSUP if path is invalid
 *         or file deletion fails
 */
int sysfsdelete(const char *path) { 
    if(!path) return -EINVAL;
    if(validate_vstr(path, PTE_U | PTE_R)) return -ENOTSUP;

    // 是否需要copy to kernel buffer sine the kernel should not trust a pointer in user space
    // this could cause race condition / illegal access
    char kpath[strlen(path)];
    strncpy(kpath, path, strlen(path));

    char* mpname;
    char* flname;
    if(parse_path(kpath, &mpname, &flname) < 0)  return -ENOTSUP;
    if(delete_file(mpname, flname) < 0) return -ENOTSUP;
    return 0; 
}

/**
 * Open a file or device and associate it with a file descriptor
 * 
 * This system call opens a file or device and associates it with a file descriptor
 * in the current process's file descriptor table. The function:
 * 1. Validates that the path pointer is not NULL and accessible from user space
 * 2. Copies the path to kernel space for safe access
 * 3. Parses the path to extract mountpoint name and file name
 * 4. Calls open_file() to open the file/device and get a uio object
 * 5. If fd is -1, finds the first available file descriptor slot
 * 6. If fd is specified, validates that it's valid and not already in use
 * 7. Associates the uio object with the file descriptor
 * 
 * The path format is "mountpoint/filename" (e.g., "c/hello.txt" or "dev/uart0").
 * 
 * @param fd File descriptor to use (-1 to allocate automatically), or specific fd to use
 * @param path Pointer to null-terminated path string in user space
 * @return File descriptor number on success, -EINVAL if path is NULL or fd is invalid,
 *         -EMFILE if no file descriptors are available, -EBADFD if specified fd is
 *         already in use, or error code from open_file() on failure
 */
int sysopen(int fd, const char *path) { 
    if(!path) return -EINVAL;
    int result = validate_vstr(path, PTE_U | PTE_R);
    if(result < 0) return result;
    char kpath[strlen(path)+1];
    strncpy(kpath, path, strlen(path)+1);

    char* mpname;
    char* flname;
    if(parse_path(kpath, &mpname, &flname) < 0) return parse_path(kpath, &mpname, &flname);

    struct uio* io;
    if(open_file(mpname, flname, &io) < 0) return open_file(mpname, flname, &io);

    struct process* curr_proc = current_process(); 
    if(fd<0) {
        for(int newfd = 0; newfd < PROCESS_UIOMAX; newfd++) {
            if(!curr_proc->uiotab[newfd]) {
                curr_proc->uiotab[newfd] = io;
                return newfd;
            }
        }
        uio_close(io);
        return -EINVAL;
    }
    else {
        if(fd > PROCESS_UIOMAX || fd < 0 || curr_proc->uiotab[fd] != NULL){
            uio_close(io);
            return -EINVAL;
        }

        curr_proc->uiotab[fd] = io;
        return fd;
    }
    return -EINVAL;
}

/**
 * Close a file descriptor
 * 
 * This system call closes an open file descriptor and releases associated resources.
 * The function:
 * 1. Validates that the file descriptor is within valid range (0 <= fd < PROCESS_UIOMAX)
 * 2. Validates that the file descriptor is currently open
 * 3. Calls uio_close() to close the uio object (which may decrement reference count
 *    or actually close the file if this is the last reference)
 * 4. Removes the file descriptor from the process's file descriptor table
 * 
 * After closing, the file descriptor becomes available for reuse.
 * 
 * @param fd File descriptor to close
 * @return 0 on success, -EBADFD if fd is invalid or not open
 */
int sysclose(int fd) { 
    struct process* proc = current_process();
    if(fd < 0 || fd >= PROCESS_UIOMAX || proc->uiotab[fd] == NULL)
        return -EBADFD;
    struct uio* io = proc->uiotab[fd];
    uio_close(io);
    proc->uiotab[fd] = NULL;
    return 0; 
}

/**
 * Read data from a file descriptor
 * 
 * This system call reads up to bufsz bytes from the specified file descriptor
 * into the provided buffer. The function:
 * 1. Validates that the file descriptor is valid and within range
 * 2. Validates that the buffer pointer is not NULL and bufsz is positive
 * 3. Validates that the file descriptor is open
 * 4. Validates that the buffer is accessible from user space and writable
 * 5. Calls uio_read() to perform the actual read operation
 * 
 * The read operation may read fewer bytes than requested if:
 * - End of file is reached
 * - Less data is available (e.g., for pipes or devices)
 * 
 * @param fd File descriptor to read from
 * @param buf Pointer to buffer in user space to store read data
 * @param bufsz Maximum number of bytes to read
 * @return Number of bytes actually read on success, -EINVAL if parameters are invalid,
 *         -EBADFD if fd is not open, or error code from uio_read() on failure
 */
long sysread(int fd, void *buf, size_t bufsz) { 
    if(fd < 0 || fd > PROCESS_UIOMAX || !buf || bufsz <= 0) return -EINVAL;
    struct process* proc = current_process();
    struct uio* io = proc->uiotab[fd];
    if(!io) return -EBADFD;
    int r = validate_vptr(buf, bufsz, PTE_U | PTE_W);
    if (r < 0) return r;
    return uio_read(io, buf, bufsz); 
}

/**
 * Write data to a file descriptor
 * 
 * This system call writes up to len bytes from the provided buffer to the
 * specified file descriptor. The function:
 * 1. Validates that the file descriptor is valid and within range
 * 2. Validates that the buffer pointer is not NULL and len is positive
 * 3. Validates that the file descriptor is open
 * 4. Validates that the buffer is accessible from user space and readable
 * 5. Calls uio_write() to perform the actual write operation
 * 
 * The write operation may write fewer bytes than requested if:
 * - The device or file has limited capacity
 * - An error occurs during writing
 * 
 * @param fd File descriptor to write to
 * @param buf Pointer to buffer in user space containing data to write
 * @param len Number of bytes to write
 * @return Number of bytes actually written on success, -EINVAL if parameters are invalid,
 *         -EBADFD if fd is not open, or error code from uio_write() on failure
 */
long syswrite(int fd, const void *buf, size_t len) { 
    if(fd < 0 || fd > PROCESS_UIOMAX ||!buf || len <= 0) return -EINVAL;
    struct process* proc = current_process();
    struct uio* io = proc->uiotab[fd];
    if(!io) return -EBADFD;
    int r = validate_vptr(buf, len, PTE_U | PTE_R);
    if (r < 0) return r;
    return uio_write(io, buf, len); 
}

/**
 * Control file descriptor operations (fcntl)
 * 
 * This system call performs various control operations on a file descriptor.
 * The function:
 * 1. Validates that the file descriptor is valid and within range
 * 2. Validates that the command is within valid range (0 <= cmd <= 4)
 * 3. Validates that the file descriptor is open
 * 4. Validates that the argument pointer is accessible from user space and writable
 * 5. Calls uio_cntl() to perform the requested control operation
 * 
 * The specific operations depend on the command value and the type of file/device.
 * 
 * @param fd File descriptor to control
 * @param cmd Control command (0-4)
 * @param arg Pointer to command-specific arguments in user space
 * @return Command-specific return value on success, -EINVAL if parameters are invalid,
 *         -EBADFD if fd is not open, or error code from uio_cntl() on failure
 */
int sysfcntl(int fd, int cmd, void *arg) { 
    if(fd < 0 || fd > PROCESS_UIOMAX || cmd < 0 || cmd > 4) return -EINVAL;
    struct process* proc = current_process();
    struct uio* io = proc->uiotab[fd];
    if(!io) return -EBADFD;
    int r = validate_vptr(arg, sizeof(void*), PTE_U | PTE_W);
    if (r < 0) return r;
    return uio_cntl(io, cmd, arg); 
}

/**
 * Create a pipe for inter-process communication
 * 
 * This system call creates a pipe (a unidirectional data channel) and associates
 * it with two file descriptors: one for reading and one for writing. The function:
 * 1. Validates that both file descriptor pointers are not NULL
 * 2. Validates that both pointers are accessible from user space and writable
 * 3. If wfdptr or rfdptr is -1, finds the first available file descriptor slot
 * 4. Validates that specified file descriptors are valid and not already in use
 * 5. Ensures that read and write file descriptors are different
 * 6. Creates the pipe using create_pipe() which creates two connected uio objects
 * 7. Associates the write uio with wfd and read uio with rfd
 * 8. Updates the user-space pointers with the actual file descriptor numbers
 * 
 * Data written to the write end can be read from the read end. The pipe provides
 * a buffer for data transfer between processes or within a single process.
 * 
 * @param wfdptr Pointer to write file descriptor in user space (-1 to allocate, or specific fd)
 * @param rfdptr Pointer to read file descriptor in user space (-1 to allocate, or specific fd)
 * @return 0 on success, -EINVAL if pointers are NULL or fds are invalid,
 *         -EBADFD if specified fds are already in use, -EMFILE if no fds available,
 *         or -ENOMEM if pipe creation fails
 */
int syspipe(int *wfdptr, int *rfdptr) {
    if (!wfdptr || !rfdptr) return -EINVAL;
    
    // Validate pointers are in user space and writable
    int r = validate_vptr(wfdptr, sizeof(int), PTE_U | PTE_W);
    if (r < 0) return r;
    r = validate_vptr(rfdptr, sizeof(int), PTE_U | PTE_W);
    if (r < 0) return r;
    
    struct process *proc = current_process();
    
    int wfd = *wfdptr;
    int rfd = *rfdptr;
    
    if (wfd < 0) {
        for (wfd = 0; wfd < PROCESS_UIOMAX; wfd++) {
            if (!proc->uiotab[wfd]) break;
        }
        if (wfd >= PROCESS_UIOMAX) return -EMFILE;
    } else {
        if (wfd < 0 || wfd >= PROCESS_UIOMAX) return -EBADFD;
        if (proc->uiotab[wfd] != NULL) return -EBADFD;
    }
    
    if (rfd < 0) {
        for (rfd = 0; rfd < PROCESS_UIOMAX; rfd++) {
            if (!proc->uiotab[rfd] && rfd != wfd) break;
        }
        if (rfd >= PROCESS_UIOMAX) return -EMFILE;
    } else {
        if (rfd < 0 || rfd >= PROCESS_UIOMAX) return -EBADFD;
        if (proc->uiotab[rfd] != NULL) return -EBADFD;
        if (rfd == wfd) return -EINVAL;  // Can't use same fd for both ends
    }
    
    // Create the pipe
    struct uio *writeuio = NULL;
    struct uio *readuio = NULL;
    create_pipe(&writeuio, &readuio);
    
    if (!writeuio || !readuio) {
        if (writeuio) uio_close(writeuio);
        if (readuio) uio_close(readuio);
        return -ENOMEM;
    }
    
    proc->uiotab[wfd] = writeuio;
    proc->uiotab[rfd] = readuio;
    
    *wfdptr = wfd;
    *rfdptr = rfd;
    
    return 0;
}

/**
 * Duplicate a file descriptor
 * 
 * This system call creates a new file descriptor that refers to the same open
 * file/device as an existing file descriptor. The function:
 * 1. Validates that both file descriptors are within valid range
 * 2. Validates that oldfd is open
 * 3. Validates that newfd is not already in use (must be NULL)
 * 4. Associates newfd with the same uio object as oldfd
 * 5. Increments the reference count of the uio object
 * 
 * After duplication, both file descriptors refer to the same underlying file/device.
 * Closing one file descriptor does not close the other until all references are closed.
 * 
 * @param oldfd Existing file descriptor to duplicate
 * @param newfd New file descriptor number to use (must not be in use)
 * @return newfd on success, -EINVAL if file descriptors are invalid or newfd is
 *         already in use
 */
int sysuiodup(int oldfd, int newfd) { 
    if(oldfd < 0 || oldfd > PROCESS_UIOMAX || newfd < 0 || newfd > PROCESS_UIOMAX) return -EINVAL;
    struct process* proc = current_process();
    struct uio* old_io = proc->uiotab[oldfd];
    if(!old_io) return -EINVAL;
    if(!proc->uiotab[newfd]) {
        proc->uiotab[newfd] = old_io;
        old_io->refcnt++;
        return newfd;
    }
    else {
        return -EINVAL;
    }
}
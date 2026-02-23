
#ifdef PROCESS_TRACE
 #define TRACE
 #endif
  
  /*!
   * @brief Enables debug messages for process.c
   */
  #ifdef PROCESS_DEBUG
  #define DEBUG
  #endif
  
 #include "process.h"
  
 #include "conf.h"
 #include "console.h"
 #include "elf.h"
 #include "error.h"
 #include "filesys.h"
 #include "heap.h"
 #include "memory.h"
 #include "misc.h"
 #include "riscv.h"
 #include "string.h"
 #include "thread.h"
 #include "trap.h"
 #include "uio.h"
  
  // COMPILE-TIME PARAMETERS
  //
  
  /*!
   * @brief Maximum number of processes
   */
  #ifndef NPROC
  #define NPROC 16
  #endif
  
  // INTERNAL FUNCTION DECLARATIONS
  //
  
  static int build_stack(void* stack, int argc, char** argv);
  
  static void fork_func(struct condition* forked, struct trap_frame* tfr);
  
  // INTERNAL GLOBAL VARIABLES
  //
  
  /*!
   * @brief The main user process struct
   */
  static struct process main_proc;
  
  static struct process* proctab[NPROC] = {&main_proc};
  
 // EXPORTED GLOBAL VARIABLES
 //
 
 char procmgr_initialized = 0;
  
// EXPORTED FUNCTION DEFINITIONS
//

/**
 * Initialize process manager
 */
void procmgr_init(void) {
      assert(memory_initialized && heap_initialized);
      assert(!procmgr_initialized);
  
      main_proc.tid = running_thread();
      main_proc.mtag = active_mspace();
      thread_set_process(main_proc.tid, &main_proc);
      procmgr_initialized = 1;
  }
  
  /**
   * Execute a new process from an ELF file
   * 
   * This function loads and executes a new user-mode process from an ELF executable file.
   * It performs the following steps:
   * 1. Resets the active memory space to clear any previous user mappings
   * 2. Loads the ELF file using elf_load() to get the entry point
   * 3. Allocates and maps a stack page at the top of user memory space
   * 4. Builds the initial user stack with command-line arguments (argc/argv)
   * 5. Sets up a trap frame with:
   *    - sepc pointing to the ELF entry point
   *    - sp pointing to the user stack
   *    - a0/a1 containing argc and argv pointer
   *    - sstatus configured for user mode (SPP=0, SPIE=1, SIE=0, SUM=1)
   * 6. Jumps to user mode using trap_frame_jump()
   * 
   * The sstatus register is configured so that sret will properly return to user mode:
   * - SPP (Supervisor Previous Privilege) = 0: indicates previous mode was user mode
   * - SPIE (Supervisor Previous Interrupt Enable) = 1: enables interrupts in user mode
   * - SIE (Supervisor Interrupt Enable) = 0: disables supervisor interrupts
   * - SUM (Supervisor User Memory access) = 1: allows supervisor to access user memory
   * 
   * @param exefile Pointer to uio object representing the ELF executable file
   * @param argc Number of command-line arguments
   * @param argv Array of argument strings (must have argc+1 elements, last is NULL)
   * @return 0 on success, negative error code on failure (e.g., from elf_load)
   */
  int process_exec(struct uio* exefile, int argc, char** argv) {
      
      struct process * p = current_process();
      reset_active_mspace();
      p->mtag = active_mspace();
  
     void (*entry)(void);
     int i = elf_load(exefile, &entry);
     if (i != 0) return i;
     
    void* stack_page = alloc_and_map_range(UMEM_END_VMA - PAGE_SIZE, PAGE_SIZE, PTE_U | PTE_R | PTE_W | PTE_X);
  
     int stksz = build_stack(stack_page,argc,argv);
    //  assert(stksz>=0);
 
     struct trap_frame tfr;
     memset(&tfr,0,sizeof(tfr));
     tfr.sepc = (void*)entry;
     tfr.sp = (void*)(UMEM_END_VMA - stksz);
    
     tfr.a0 = argc;
     tfr.a1 = (long)(UMEM_END_VMA-PAGE_SIZE+(PAGE_SIZE-stksz));

     unsigned long sstatus = csrr_sstatus();
     sstatus |= (RISCV_SSTATUS_SPIE | RISCV_SSTATUS_SUM);
     sstatus &= ~(RISCV_SSTATUS_SPP | RISCV_SSTATUS_SIE);
     tfr.sstatus = sstatus;

     void* stack_anchor = running_thread_stack_base();
     trap_frame_jump(&tfr, (void*)((char*)stack_anchor - sizeof(struct trap_frame)));
     return 0;
  }
  
  /**
   * Create a new child process by forking the current process
   * 
   * This function implements the fork() system call functionality. It creates
   * a new child process that is an exact copy of the parent process, except:
   * - The child has its own process structure and memory space
   * - The child's return value from fork() is 0 (stored in a0)
   * - The parent's return value from fork() is the child's thread ID
   * 
   * The function performs the following steps:
   * 1. Finds an available slot in the process table for the child
   * 2. Allocates a new process structure for the child
   * 3. Copies all open file descriptors (uio objects) from parent to child,
   *    incrementing reference counts to share the same file objects
   * 4. Clones the parent's memory space using clone_active_mspace(), which
   *    creates a deep copy of user pages and shallow copy of kernel pages
   * 5. Copies the parent's trap frame and modifies a0 to 0 (child return value)
   * 6. Spawns a new thread for the child that will execute fork_func()
   * 7. Associates the child process with the new thread
   * 8. Waits for the child thread to finish using the trap frame before returning
   * 
   * The child process will continue execution from the same point where fork()
   * was called, but with a0=0 to distinguish it as the child.
   * 
   * @param tfr Pointer to trap frame containing the parent's CPU state at fork time
   * @return Child thread ID on success (parent), 0 in child process, negative error code on failure
   */
  int process_fork(const struct trap_frame* tfr) {
      // Creates a new process struct for the child
      size_t i = 1;
      while(i < NPROC){
         if(proctab[i] == NULL) break;
         i++;
      }
      if (i == NPROC) {
         kprintf("no process");
         return -EINVAL;
      }
      struct process * child = kcalloc(1, sizeof(struct process));
 
      // copies the parent's I/O objects and spawns a new thread for the child
      struct process * parent = current_process();
      for (size_t i = 0; i < PROCESS_UIOMAX; i++){
         if(parent -> uiotab[i]){
              uio_addref(parent->uiotab[i]);
             child->uiotab[i] = parent -> uiotab[i];
         } else{
             child->uiotab[i] = NULL;
         }
      }
 
      struct condition fork;
      condition_init(&fork, "fork");
 
 
      // The child thread uses the parent's trap frame to return to U mode
      long child_mtag = clone_active_mspace();
      struct trap_frame * child_tf = kmalloc(sizeof(struct trap_frame));
      if (child_tf == NULL){
         switch_mspace(child_mtag);
         discard_active_mspace();
         kfree(child);
      }
      memcpy(child_tf, tfr ,sizeof(struct trap_frame));
      child_tf -> a0 = 0;
      int child_tid = spawn_thread("fork child", (void (*)(void))fork_func, &fork, child_tf); 
      if (child_tid < 0) {
         switch_mspace(child_mtag);
         discard_active_mspace();
         kfree(child_tf);
         kfree(child);
         return child_tid;
      }
      child->mtag = child_mtag;
      thread_set_process(child_tid, child);
      proctab[i] = child;
      condition_wait(&fork);
 
 
      // signaling the parent that it is done with the trap frame.
      return child_tid;
  }
  
  /**
   * Exit current process and clean up resources
   * 
   * This function performs cleanup when a process exits. It:
   * 1. Closes all open file descriptors (uio objects) associated with the process
   * 2. Discards the process's memory space (unmaps and frees all user pages)
   * 3. Exits the current thread, which removes it from the scheduler
   * 
   * After this function is called, the process's resources are freed and the
   * thread will be removed from execution. The function does not return.
   */
  void process_exit(void) {
      struct process * p = current_process();
      for (size_t i = 0; i < PROCESS_UIOMAX; i++) {
          if(p->uiotab[i]){
             uio_close(p->uiotab[i]);
             p->uiotab[i] = NULL;
          } 
      }
      discard_active_mspace();
      running_thread_exit();
  }
  
  // INTERNAL FUNCTION DEFINITIONS
  //
  
  /**
   * \brief Builds the initial user stack for a new process.
   *
   * Builds the stack for a new process, including the argument vector (\p argv)
   * and the strings it points to. Note that \p argv must contain \p argc + 1
   * elements (the last one is a NULL pointer).
   *
   * Remember to round the final stack size up to a multiple of 16 bytes
   * (RISC-V ABI requirement).
   *
   * \param[in,out] stack  Pointer to the stack page (destination buffer).
   * \param[in]     argc   Number of arguments in \p argv.
   * \param[in]     argv   Array of argument pointers; length is \p argc+1 and
   *                       \p argv[argc] must be NULL.
   *
   * \return Size of the stack page on success; negative error code on failure.
   */
  int build_stack(void* stack, int argc, char** argv) {
      size_t stksz, argsz;
      uintptr_t* newargv;
      char* p;
      int i;
  
      // We need to be able to fit argv[] on the initial stack page, so _argc_
      // cannot be too large. Note that argv[] contains argc+1 elements (last one
      // is a NULL pointer).
  
      if (PAGE_SIZE / sizeof(char*) - 1 < argc) return -ENOMEM;
  
      stksz = (argc + 1) * sizeof(char*);
  
      // Add the sizes of the null-terminated strings that argv[] points to.
  
      for (i = 0; i < argc; i++) {
          argsz = strlen(argv[i]) + 1;
          if (PAGE_SIZE - stksz < argsz) return -ENOMEM;
          stksz += argsz;
      }
  
      // Round up stksz to a multiple of 16 (RISC-V ABI requirement).
  
      stksz = ROUND_UP(stksz, 16);
      assert(stksz <= PAGE_SIZE);
  
      // Set _newargv_ to point to the location of the argument vector on the new
      // stack and set _p_ to point to the stack space after it to which we will
      // copy the strings. Note that the string pointers we write to the new
      // argument vector must point to where the user process will see the stack.
      // The user stack will be at the highest page in user memory, the address of
      // which is `(UMEM_END_VMA - PAGE_SIZE)`. The offset of the _p_ within the
      // stack is given by `p - newargv'.
  
      newargv = stack + PAGE_SIZE - stksz;
      p = (char*)(newargv + argc + 1);
  
      for (i = 0; i < argc; i++) {
          newargv[i] = (UMEM_END_VMA - PAGE_SIZE) + ((void*)p - (void*)stack);
          argsz = strlen(argv[i]) + 1;
          memcpy(p, argv[i], argsz);
          p += argsz;
      }
  
      newargv[argc] = 0;
      return stksz;
  }
  
  /**
   * Function executed by the child process thread after fork
   * 
   * This function is called in the child thread context after process_fork() creates
   * a new child process. It performs the following steps:
   * 1. Gets the child process structure and switches to the child's memory space
   * 2. Signals the parent process (via condition_broadcast) that the child has
   *    finished using the trap frame, allowing the parent to continue
   * 3. Jumps to user mode using trap_frame_jump() with the copied trap frame
   * 
   * The trap frame contains the state from the parent at the time of fork, but
   * with a0 modified to 0 (indicating this is the child process). When this
   * function jumps to user mode, the child process will continue execution from
   * the same point where the parent called fork, but with a0=0 to distinguish
   * it as the child.
   * 
   * This function does not return - it transfers control to user mode.
   * 
   * @param done Pointer to condition variable used to signal the parent process
   * @param tfr Pointer to trap frame containing the child's initial CPU state
   */
  void fork_func(struct condition* done, struct trap_frame* tfr) {
      struct process * child = current_process();
      switch_mspace(child->mtag);
      condition_broadcast(done);
      void * stack_anchor = running_thread_stack_base();
      trap_frame_jump(tfr, (void *)((char*) stack_anchor - sizeof(struct trap_frame)));
  }
#include "types.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "mmu.h"
#include "x86.h"
#include "proc.h"
#include "spinlock.h"
#include "procinfo.h"

struct {
  struct spinlock lock;
  struct proc proc[NPROC];
} ptable;

static struct proc *initproc;

int nextpid = 1;
extern void forkret(void);
extern void trapret(void);

static void wakeup1(void *chan);

struct spinlock pid_threadlock;
struct spinlock wait_threadlock;

void
pinit(void)
{
  initlock(&ptable.lock, "ptable");
  
}

// Must be called with interrupts disabled
int
cpuid() {
  return mycpu()-cpus;
}

// Must be called with interrupts disabled to avoid the caller being
// rescheduled between reading lapicid and running through the loop.
struct cpu*
mycpu(void)
{
  int apicid, i;
  
  if(readeflags()&FL_IF)
    panic("mycpu called with interrupts enabled\n");
  
  apicid = lapicid();
  // APIC IDs are not guaranteed to be contiguous. Maybe we should have
  // a reverse map, or reserve a register to store &cpus[i].
  for (i = 0; i < ncpu; ++i) {
    if (cpus[i].apicid == apicid)
      return &cpus[i];
  }
  panic("unknown apicid\n");
}

// Disable interrupts so that we are not rescheduled
// while reading proc from the cpu structure
struct proc*
myproc(void) {
  struct cpu *c;
  struct proc *p;
  pushcli();
  c = mycpu();
  p = c->proc;
  popcli();
  return p;
}

//PAGEBREAK: 32
// Look in the process table for an UNUSED proc.
// If found, change state to EMBRYO and initialize
// state required to run in the kernel.
// Otherwise return 0.
static struct proc*
allocproc(void)
{
  struct proc *p;
  char *sp;

  acquire(&ptable.lock);

  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++)
    if(p->state == UNUSED)
      goto found;

  release(&ptable.lock);
  return 0;

found:
  p->state = EMBRYO;
  p->pid = nextpid++;
  p->tmask = 0; // initialise tmask
  release(&ptable.lock);

///////////Initialise Spin Lock///////////////
  //initlock(&p->thread_lock, "thread_lock"); 
/////////////////////////
 

  // Allocate kernel stack.
  if((p->kstack = kalloc()) == 0){
    p->state = UNUSED;
    return 0;
  }
  sp = p->kstack + KSTACKSIZE;

  // Leave room for trap frame.
  sp -= sizeof *p->tf;
  p->tf = (struct trapframe*)sp;

  // Set up new context to start executing at forkret,
  // which returns to trapret.
  sp -= 4;
  *(uint*)sp = (uint)trapret;


  sp -= sizeof *p->context;
  p->context = (struct context*)sp;
  memset(p->context, 0, sizeof *p->context);
  p->context->eip = (uint)forkret;

  return p;
}

//PAGEBREAK: 32
// Set up first user process.
void
userinit(void)
{
  struct proc *p;
  extern char _binary_initcode_start[], _binary_initcode_size[];

  p = allocproc();
  
  initproc = p;
  if((p->pgdir = setupkvm()) == 0)
    panic("userinit: out of memory?");
  inituvm(p->pgdir, _binary_initcode_start, (int)_binary_initcode_size);
  p->sz = PGSIZE;
  memset(p->tf, 0, sizeof(*p->tf));
  p->tf->cs = (SEG_UCODE << 3) | DPL_USER;
  p->tf->ds = (SEG_UDATA << 3) | DPL_USER;
  p->tf->es = p->tf->ds;
  p->tf->ss = p->tf->ds;
  p->tf->eflags = FL_IF;
  p->tf->esp = PGSIZE;
  p->tf->eip = 0;  // beginning of initcode.S

  safestrcpy(p->name, "initcode", sizeof(p->name));
  p->cwd = namei("/");

  // this assignment to p->state lets other cores
  // run this process. the acquire forces the above
  // writes to be visible, and the lock is also needed
  // because the assignment might not be atomic.
  acquire(&ptable.lock);

  p->state = RUNNABLE;
  release(&ptable.lock);
}

// Grow current process's memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint sz;
  struct proc *curproc = myproc();
  //struct spinlock* lock;

  // Critical section
  acquire(&ptable.lock);
  sz = curproc->sz;
  if(n > 0){
    if((sz = allocuvm(curproc->pgdir, sz, sz + n)) == 0)
      return -1;
  } else if(n < 0){
    if((sz = deallocuvm(curproc->pgdir, sz, sz + n)) == 0)
      return -1;
  }
  curproc->sz = sz;
  release(&ptable.lock);  // Release lock after modification is done
  switchuvm(curproc);
  return 0;
}

// Create a new process copying p as the parent.
// Sets up stack to return as if from system call.
// Caller must set state of returned proc to RUNNABLE.
int
fork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *curproc = myproc();

  // Allocate process.
  if((np = allocproc()) == 0){
    return -1;
  }

  // Copy process state from proc.
  if((np->pgdir = copyuvm(curproc->pgdir, curproc->sz)) == 0){
    kfree(np->kstack);
    np->kstack = 0;
    np->state = UNUSED;
    return -1;
  }
  np->sz = curproc->sz;
  np->parent = curproc;
  *np->tf = *curproc->tf;

  // Clear %eax so that fork returns 0 in the child.
  np->tf->eax = 0;

  for(i = 0; i < NOFILE; i++)
    if(curproc->ofile[i])
      np->ofile[i] = filedup(curproc->ofile[i]);
  np->cwd = idup(curproc->cwd);

  safestrcpy(np->name, curproc->name, sizeof(curproc->name));

  // copy trace mask from parent
  np->tmask = curproc->tmask; 

  pid = np->pid;

  acquire(&ptable.lock);

  np->state = RUNNABLE;

  release(&ptable.lock);

  return pid;
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait() to find out it exited.
void
exit(void)
{
  struct proc *curproc = myproc();
  struct proc *p;
  int fd;

  if(curproc == initproc)
    panic("init exiting");

  // Close all open files.
  for(fd = 0; fd < NOFILE; fd++){
    if(curproc->ofile[fd]){
      fileclose(curproc->ofile[fd]);
      curproc->ofile[fd] = 0;
    }
  }

  begin_op();
  iput(curproc->cwd);
  end_op();
  curproc->cwd = 0;

  acquire(&ptable.lock);

  // Parent might be sleeping in wait().
  wakeup1(curproc->parent);
  /////////////////////////////////////
//Kill all threads that share the current process's address space (pgdir).
  // for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
  //   if(p != curproc && p->pgdir == curproc->pgdir && p->parent == curproc) {
  //     // If it's a thread sharing the address space, kill it and assign it to initproc.
  //     p->killed = 1;
  //     p->parent = initproc;

  //     // Mark it as ZOMBIE if it is not already, so it can be reaped by initproc.
  //     if(p->state == RUNNABLE || p->state == SLEEPING) {
  //       p->state = ZOMBIE;
  //       wakeup1(initproc);
  //     }
  //   }
  // }

  // // Pass abandoned children (non-thread processes) to initproc, but only if they don't share the address space.
  // for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
  //   if(p->parent == curproc && p->pgdir != curproc->pgdir){
  //     // Reassign only processes (not threads) to initproc.
  //     p->parent = initproc;
  //     if(p->state == ZOMBIE)
  //       wakeup1(initproc);
  //   }
  // }

  ///////////////////////////////////

  // Pass abandoned children to init.
  // for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
  //   if(p->parent == curproc){
  //     p->parent = initproc;
  //     if(p->state == ZOMBIE)
  //       wakeup1(initproc);
  //   }

  //   if (p != initproc && p != curproc &&  p->parent == curproc) { // p->pgdir == curproc->pgdir &&
  //     //p->pgdir == curproc->pgdir &&
  //     p->killed = 1;
  //     p->parent = initproc;
  //     wakeup1(initproc);
  //   }
  // }

//////////////////// 1 for loop idea /////////////
for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
    // Case 1: Kill threads that share the same address space (pgdir).
    if(p != curproc && p->pgdir == curproc->pgdir && p->parent == curproc) {
      // Kill the thread and reassign to initproc.
      p->killed = 1;
      p->parent = initproc;

      // Move thread to ZOMBIE state if it's not already.
      if(p->state == RUNNABLE || p->state == SLEEPING) {
        // p->state = ZOMBIE;
        wakeup1(initproc);  // Notify initproc to reap it.
      }
    }

    // Case 2: Reassign non-thread child processes to initproc.
    else if(p->parent == curproc && p->pgdir != curproc->pgdir) {
      // Reassign child processes that don't share the address space.
      p->parent = initproc;
      if(p->state == ZOMBIE)
        wakeup1(initproc);  // Notify initproc to reap it.
    }
  }





  // Jump into the scheduler, never to return.
  curproc->state = ZOMBIE;
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
wait(void)
{
  struct proc *p, *p2;
  int havekids, pid, references;
  struct proc *curproc = myproc();
  
  acquire(&ptable.lock);
  for(;;){
    // Scan through table looking for exited children.
    havekids = 0;
    for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
      if(p->parent != curproc)
        continue;


      // If it's a thread (shares the same pgdir), skip it.
      if (p->pgdir == curproc->pgdir)
        continue;

      // Check if teh terminating process (p) has any threads that share the same pgdir () address space 
      references = 0;
      for(p2 = ptable.proc; p2 < &ptable.proc[NPROC]; p2++){
        if (p2->pgdir == p->pgdir) 
          references += 1;
      }
      /////////////////////////////////////////////////////////
       havekids = 1;
      if(p->state == ZOMBIE){
        // Found one.
        pid = p->pid;
        
        if (references == 1) {
          freevm(p->pgdir);  // Only free if no other process shares this pgdir.
        }
        kfree(p->kstack);
        p->kstack = 0;
        p->pid = 0;
        p->parent = 0;
        p->name[0] = 0;
        p->killed = 0;
        p->state = UNUSED;
        release(&ptable.lock);
        return pid;
      }
    }

    // No point waiting if we don't have any children.
    if(!havekids || curproc->killed){
      release(&ptable.lock);
      return -1;
    }

    // Wait for children to exit.  (See wakeup1 call in proc_exit.)
    sleep(curproc, &ptable.lock);  //DOC: wait-sleep
  }
}

//PAGEBREAK: 42
// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run
//  - swtch to start running that process
//  - eventually that process transfers control
//      via swtch back to the scheduler.


// Round robin scheduler
void
rr_scheduler(void)
{
  struct proc *p;
  struct cpu *c = mycpu();
  int norunnable=1; 
  c->proc = 0;
  
  for(;;){
    // Enable interrupts on this processor.
    sti();
    norunnable=1; 
    // Loop over process table looking for process to run.
    acquire(&ptable.lock);
    for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
      if(p->state != RUNNABLE)
        continue;

      norunnable=0; 
      // Switch to chosen process.  It is the process's job
      // to release ptable.lock and then reacquire it
      // before jumping back to us.
      c->proc = p;
      switchuvm(p);
      p->state = RUNNING;

      swtch(&(c->scheduler), p->context);
      switchkvm();

      // Process is done running for now.
      // It should have changed its p->state before coming back.
      c->proc = 0;
    }
    release(&ptable.lock);

    if(norunnable) hlt(); // put cpu in a sleep state, if no runnable processes in the queue (contribution by Daniel Herald)
  }
}

void scheduler(void)
{
  rr_scheduler(); 
  __builtin_unreachable(); // this is to tell the compiler that this function does not return
}


// Enter scheduler.  Must hold only ptable.lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->ncli, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if(!holding(&ptable.lock))
    panic("sched ptable.lock");
  if(mycpu()->ncli != 1)
    panic("sched locks");
  if(p->state == RUNNING)
    panic("sched running");
  if(readeflags()&FL_IF)
    panic("sched interruptible");
  intena = mycpu()->intena;
  swtch(&p->context, mycpu()->scheduler);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  acquire(&ptable.lock);  //DOC: yieldlock
  myproc()->state = RUNNABLE;
  sched();
  release(&ptable.lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch here.  "Return" to user space.
void
forkret(void)
{
  static int first = 1;
  // Still holding ptable.lock from scheduler.
  release(&ptable.lock);

  if (first) {
    // Some initialization functions must be run in the context
    // of a regular process (e.g., they call sleep), and thus cannot
    // be run from main().
    first = 0;
    iinit(ROOTDEV);
    initlog(ROOTDEV);
  }

  // Return to "caller", actually trapret (see allocproc).
}

// Atomically release lock and sleep on chan.
// Reacquires lock when awakened.
void
sleep(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();
  
  if(p == 0)
    panic("sleep");

  if(lk == 0)
    panic("sleep without lk");

  // Must acquire ptable.lock in order to
  // change p->state and then call sched.
  // Once we hold ptable.lock, we can be
  // guaranteed that we won't miss any wakeup
  // (wakeup runs with ptable.lock locked),
  // so it's okay to release lk.
  if(lk != &ptable.lock){  //DOC: sleeplock0
    acquire(&ptable.lock);  //DOC: sleeplock1
    release(lk);
  }
  // Go to sleep.
  p->chan = chan;
  p->state = SLEEPING;

  sched();

  // Tidy up.
  p->chan = 0;

  // Reacquire original lock.
  if(lk != &ptable.lock){  //DOC: sleeplock2
    release(&ptable.lock);
    acquire(lk);
  }
}

//PAGEBREAK!
// Wake up all processes sleeping on chan.
// The ptable lock must be held.
static void
wakeup1(void *chan)
{
  struct proc *p;

  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++)
    if(p->state == SLEEPING && p->chan == chan) 
      p->state = RUNNABLE;
}

// Wake up all processes sleeping on chan.
void
wakeup(void *chan)
{
  acquire(&ptable.lock);
  wakeup1(chan);
  release(&ptable.lock);
}

// Kill the process with the given pid.
// Process won't exit until it returns
// to user space (see trap in trap.c).
int
kill(int pid)
{
  struct proc *p;

  acquire(&ptable.lock);
  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
    if(p->pid == pid){
      p->killed = 1;
      // Wake process from sleep if necessary.
      if(p->state == SLEEPING) 
        p->state = RUNNABLE; 
      release(&ptable.lock);
      return 0;
    }
  }
  release(&ptable.lock);
  return -1;
}

//PAGEBREAK: 36
// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
  [UNUSED]    "unused",
  [EMBRYO]    "embryo",
  [SLEEPING]  "sleep ",
  [RUNNABLE]  "runble",
  [RUNNING]   "run   ",
  [ZOMBIE]    "zombie"
  };
  int i;
  struct proc *p;
  char *state;
  uint pc[10];

  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
    if(p->state == UNUSED)
      continue;
    if(p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    cprintf("%d %s %s", p->pid, state, p->name);
    if(p->state == SLEEPING){
      getcallerpcs((uint*)p->context->ebp+2, pc);
      for(i=0; i<10 && pc[i] != 0; i++)
        cprintf(" %p", pc[i]);
    }
    cprintf("\n");
  }
}


int 
join(void **stack){
  struct proc *p, *p1;
  int havekids, pid;
  struct proc *curproc = myproc();
  int refs =0;

  acquire(&ptable.lock);
  for(;;){
    // Scan through table looking for exited children.
    havekids = 0;
    for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
      // If the thread/process do not have teh same pgdir, continue
      if(p->parent != curproc || p->pgdir != curproc->pgdir)
        continue;
      havekids = 1;

      if(p->state == ZOMBIE){
        // Found one.
        pid = p->pid;
        refs =0;
        for (p1 = ptable.proc; p1 <&ptable.proc[NPROC]; p1++){
          if (p1->state != UNUSED && p1->pgdir == p->pgdir) refs++;
        }

        if (refs == 1)
        {
          freevm(p->pgdir);
        }
        
        p->pid = 0;
        p->parent = 0;
        p->name[0] = 0;
        p->killed = 0;
        p->state = UNUSED;
        p->pgdir = 0;
        kfree(p->kstack);
        p->kstack = 0;
        *stack = p->thread_stack;  
        release(&ptable.lock);
        return pid;
      }

    } // Inner for loop
    if (!havekids || curproc->killed) {
      release(&ptable.lock);
      return -1;
    }
    sleep(curproc, &ptable.lock); //wait for the thread to exit bro
  } // Outer for loop
}

int
clone(void (*fcn)(void *, void *), void *arg1, void *arg2, void *stack)
{
    int pid;
    struct proc *np;
    struct proc *curproc = myproc();
    void* sp = (void*)((char*)stack + PGSIZE); // Stack starts at the top of the allocated page

    // Allocate a new process
    if ((np = allocproc()) == 0) {
        return -1;
    }

    // Copy process state from parent
    np->pgdir = curproc->pgdir;  // Share address space
    np->sz = curproc->sz;        // Share size
    np->parent = curproc;        // Set parent process
    *np->tf = *curproc->tf;      // Copy the parent's trapframe
    np->tickets = curproc->tickets;  // If using the lottery scheduler

    // Set up stack and function call arguments
    sp -= sizeof(void *);        // Push arg2
    *(void **)sp = arg2;

    sp -= sizeof(void *);        // Push arg1
    *(void **)sp = arg1;

    sp -= sizeof(void *);        // Push fake return address
    *(void **)sp = (void *)0xffffffff;

    // Set up the trapframe to use the new stack
    np->tf->esp = (uint)sp;      // Point ESP to the new stack
    np->tf->eip = (uint)fcn;     // Set EIP to the function pointer

    // Copy open files and working directory
    for (int i = 0; i < NOFILE; i++) {
        if (curproc->ofile[i]) {
            np->ofile[i] = filedup(curproc->ofile[i]);
        }
    }
    np->cwd = idup(curproc->cwd);

    // Mark this as a thread by storing the stack address
    np->thread_stack = stack;

    pid = np->pid;               // Save the PID

    // Copy the process name for debugging purposes
    safestrcpy(np->name, curproc->name, sizeof(curproc->name));

    // Set process state to RUNNABLE
    acquire(&ptable.lock);
    np->state = RUNNABLE;
    release(&ptable.lock);

    return pid;  // Return the PID of the new thread
}



// int 
// clone(void(*fcn)(void *, void *), void *arg1, void *arg2, void *stack) 
// {
//   int pid; 
//   struct proc *np;
//   struct proc *curproc = myproc();
//   //char sp = (char)stack + PGSIZE; // Point the stack at the top for function arguments
//   void* sp = (void *) ((char*)stack + PGSIZE);
//   // Allocate process.
//   if((np = allocproc()) == 0){
//     return -1;
//   }

//   // Copy process state from proc for the thread
//   np->pgdir = curproc->pgdir;      // Share address space

//   np->sz = curproc->sz;           // Share size
//   np->parent = curproc;            // Set parent process
//   *np->tf = *curproc->tf;         // Copy trapframe
//   np->tickets = curproc->tickets;  // Copy the tickets, if using teh lottery scheduler
//   // Remmeber rabie Stack grows downwards
//   //sp -= sizeof(void *); // for the return address can be anything dont need to modify the value
//   for(int i = 0; i < NOFILE; i++) {
//     if(curproc->ofile[i]) {
//       np->ofile[i] = filedup(curproc->ofile[i]);
//     }
//   }
//   np->cwd = idup(curproc->cwd);

//   sp -= sizeof(void *); // Push arg2 (last argument)
//   *(void **)sp = arg2;

//   sp -= sizeof(void *); // Push arg1 (first argument)
//   *(void **)sp = arg1;

//   sp -= sizeof(void *); // Push fake return address
//   *(void **)sp = (void *)0xffffffff;

//   np->tf->esp = (uint)sp;
//   np->tf->eip = (uint) fcn; // Instruction pointer to teh function
//   np->thread_stack = stack;
//   pid = np->pid; // assign the pid
  
//   safestrcpy(np->name, curproc->name, sizeof(curproc->name));
//   acquire(&ptable.lock);
//   np->state = RUNNABLE;
//   release(&ptable.lock);
//   return pid;
// }
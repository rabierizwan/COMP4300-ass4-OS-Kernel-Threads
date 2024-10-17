# COMP3300/COMP6330 Assignment 4 -- Kernel Threads

## Deadline and submission instructions

**Deadline: Monday, 28 October 2024, 5pm Canberra time**

**Late submission penalty: 100% of total mark** 


- Fork this repository to your own namespace. 
    * **Make sure** that the 'visibility' of your fork is set to **private**.
    * **Make sure** that you select _your_ namespace. (this is only applicable to students who have greater than normal Gitlab access - others will only be able to select their own namespace.)
    * **DO NOT RENAME THE PROJECT - LEAVE THE NAME AND URL SLUG EXACTLY AS IS**
    * You may notice an additional member in your project - `comp3300-2024-s2-marker`. **Do not remove this member from your project**.

- Clone the repository to your machine. You most likely will have to use HTTPS for this as SSH is unavailable to most connections.

- Make sure to commit and push to the Gitlab regularly to save your work.
 
- Make sure your work is **committed and pushed** to this repository **before** the deadline (accounting for extensions/EAPs). 
  - As per the usual, a 100% late submission deduction applies.

- Make sure you complete the [Statement of Originality](./statement-of-originality.md) for this assignment. An incomplete Statement of Originality may result in your submission to be considered invalid. 

- Once your work has been pushed to your Gitlab, you do not need to do anything further! We are able to fork your submissions for marking.
  - You can double check your submission status by going to your fork of the assignment and checking for your most recent commit.
  - Don't be afraid to ask questions about the process in the labs or on EdStem!


# Problem description

This assignment is a continuation of Lab 05 on building kernel threads and the user level APIs for thread creation. You will implement two system calls, clone() and join(), to implement, and two user library thread_create() and thread_join() that provide a more user-friendly interface to clone() and join(). Additionally you will need to modify some various parts of the kernel to accommodate multi-threading. 
Further details are explained below. 

### The new clone() syscall

This is as described in Lab 05 specification; repeated here for convenience. 
The interface to the syscall clone() is as follows: 

```
int clone(void(*fcn)(void*, void *), void *arg1, void *arg2, void *stack)
```

This call creates a new kernel thread which shares the calling process's address space. File descriptors are copied as in `fork()`. The new process uses `stack` as its
user stack, which is passed two arguments (`arg1` and `arg2`) and uses a fake
return PC (`0xffffffff`); a proper thread will simply call `exit()` when it is
done (and not `return`). 

The stack should be one page in size and **page-aligned**. The new thread starts executing at the address specified by `fcn`. As with `fork()`, the PID of the new thread is returned to the parent
(for simplicity, threads each have their own process ID).

### The new join() syscall

The join() call has the following signature: 

```
int join(void **stack)
```

This call waits for a child thread that _shares the address space with the calling process_ to exit. It returns the PID of waited-for child or -1 if none. The location of  the child's user stack is copied into the argument `stack` (which can then be freed). Note in particular:

- `join()` should not wait for a child process that it does not share the address space with -- that is the job of `wait()`. 

- The argument `stack` is a pointer to a pointer of a stack. Normally this is the stack address passed to the `clone()` syscall when creating a thread. This also means that the `clone()` syscall must somehow record this stack address in the process structure when it is called, so that the `join()` call can later return it. 
You are free to modify the `struct proc` (in `kernel/proc.h`) to accommodate this addtional information. 

### The user-level thread library

You will implement a thread library as an interface to `clone()` and `join()`. This mainly has to do with managing the stack that is passed to `clone()` and returned from `join()`. 
The two functions you must implement are: 

```
int thread_create(void (*start_routine)(void *, void *), void *arg1, void *arg2);
int thread_join();
```

The requirements for `thread_create()` are as follows:

- The first argument `start_routine` is the function that the thread will run (so this is what is passed to the `fcn` parameter of the `clone()` syscall), and the remaining arguments are the two arguments that `start_routine` expects (so these two arguments correspond directly to `arg1` and `arg2` of the `clone()` syscall). 

- `thread_create()` returns the pid of the thread, if the thread is successfully created. Otherwise it returns -1. 

- `thread_create()` is responsible for creating the user space stack to pass to `clone()`. This must be done through `malloc()` -- so you are not allowed to pass a statically declared array for example, and if you do so, your code will likely fail the majority of the tests. Note that you must ensure that the stack address you pass to `clone()` is page-aligned -- see further hints below on how to do this (`malloc()` is not guaranteed to return a page-aligned address). 

The `thread_join()` function will call `join()` and ensure:

- The stack associated with the exiting thread is freed (using `free()`) -- since this was allocated using `malloc()`. 

- On success, `thread_join()` should return 0, and on failure it should return -1. 


### The wait() syscall

You will need to adjust the wait() syscall so that it waits only for a child process that does not share the address space with the current process executing wait(). A couple of important things to note when modifying wait(): 
The wait() syscall is the place where the page directory and the mapped pages of the process are freed (using `freevm()`). Make sure that when you call `freevm()`, there are no other processes that share the same address space with the process calling `freevm()` -- otherwise you risk kernel panic.


### The exit() syscall

As per the POSIX specification, when a process exits, all its threads should be killed -- but its child processes (that do not share its address space) should be left alone. Some things you need to pay attention to when implementing this feature:

- Make sure that when you kill a child thread, set its parent to `initproc` and wake up the `initproc` (using `wakeup1()` function) -- this is so that the `initproc` is aware that there is a thread to be reapedit next time it is scheduled to run. 


## Some hints

The main difference between this assignment and Lab 05 is the additional dynamic memory management you need to do, both at the user space and in the kernel space. 

- In the user space, if there are multiple threads running and two or more call malloc or free, there can be a potential race condition in reading/writing to the free pointers maintained by the malloc library (in `user/umalloc.c`). This could easily corrupt the heap data structure and crash your program. You will need to implement a user level lock and use this lock to ensure mutual exclusion when updating heap meta data. A simple spinlock library has been provided for you (in `user/ulock.c`) -- so you can use this or create your own. 

- `malloc()` in `xv6` uses `sbrk()` system call to grow the process heap size when it runs out of free memory. In turn, `sbrk()` calls `growproc()` (in `kernel/proc.c`) to allocate additional memory pages and update the page table (`pgdir` field in `struct proc`), and to adjust the "size" of the process (the `sz` field in `struct proc`) accordingly. Multiple processes sharing the same address space means that both `pgdir` and `sz` can potentially be updated concurrently by different processes, which could create a race condition and potentially causes kernel panic. You would need to ensure that read/write to these structures are mutually exclusive, so you would need another lock to guard these structures. 

- The stack address passed to `clone()` must be of one page in length and is  page-aligned (i.e., the address must be a multiple of page size). Note that `malloc()` may not return a page-aligned address, so to ensure that you get a page-aligned address, you could malloc two pages, and find the closest aligned address from the address returned from malloc. Since we allocated two pages, this will ensure that there is still at least 1 page memory available after this adjustment. So let's say that the address returned by malloc is 16, so we have the following situation:

    ```
    [16 bytes][-------- 4096 bytes -------]|[--- 4080 bytes --][16 bytes]|
    |        |                             |                   |         |
    A        page boundary                 page boundary       B         page boundary
    ```

    Let's say malloc() returns two pages at this range [A, B]. Then A + 16 should be the address use for the stack passed to `clone()` -- so `clone` will actually see the stack in the range [A+16, A+4112], which is still contained within the allocated space [A,B]. 

    That is the easy part. The tricky part is to make sure that the stack returned by `join()` can be freed. Using the above example, `join` would return the address A+16 that we passed to `clone`, so it's not the address that we should free (it will likely cause heap corruption if we did). So we have to somehow store that piece of information about the 16 byte adjustment to the stack address. This part is left as an exercise for you. 

# Submission requirements

For this assignment, there is no restriction on which files you may modify. However any modifications you make must not change the structure of the xv6 OS completely, and you are not allowed to add any new files or change the directory structure. Since this assignment can be solved by minor modifications to a handful of files, any excessive modification (e.g., replacing most files in the kernel with known variants of xv6 available online, changing the directory structures, etc) will be flagged as a potential academic misconduct case. 

Please note that during assessment, we will replace the `user/a4tests.c` file with a variant which will test the same scenarios but with minor differences in some details. So make sure you do not change the APIs required by this test file, or you will risk your assignment failing all tests. 

The necessary constants and definitions to patch the syscall from the user space to the kernel have already been done for you. Similarly, the necessary header files for the new thread library and the lock library have been provided (in `user/ulock.c`). All you have to do is to implement the actual functions that perform the mapping/unmapping; for the thread library, this is located in `user/thread.c`.


# Testing your implementation

We have provided a test program `user/a4tests.c` to test your implementation. 
There are a total of 16 test cases -- see the file [tests.md](./tests.md) for the description of each test, and the source code of `a4tests.c` for further details.  

# Marking guidelines

- In the marking process, we will copy only the files listed in the "Submisison Requirements" section to our internal xv6 repository for testing. If the resulting repository compiles, we will proceed to the next stage. If not, you will get 0 mark, so **make sure that your implementation changes only a subset of the above files**, otherwise you risk your assignment to be considered invalid.

- Your implementation will be tested against the 16 scenarios as described in [tests.md](./tests.md). Each scenario is worth 6.25% of the total mark for this assignment. The tests will be done semi-automatically, using a variant of the provided test program (`user/a4tests.c`).  

- Your mark is based on the number of tests you pass. However, we will also perform manual inspection of source code, for compliance checks and for plagiarim checks. 

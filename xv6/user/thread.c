#include "types.h"
#include "user.h"
#define PGSIZE          4096

// [16 bytes][-------- 4096 bytes -------]|[--- 4080 bytes --][16 bytes]|
// |        |                             |                   |         |
// A        page boundary                 page boundary       B         page boundary

void* page_aligned(int size) {
  // Stack of size 
  void* user_stack = malloc(size);
  if (user_stack == 0) {
    printf(1, "Error in malloc");
    return 0;
  }

  void* aligned_ptr = (void *) ((unsigned long)(user_stack +  PGSIZE) & ~(PGSIZE - 1));
  ((void **)aligned_ptr)[-1] = user_stack;
  return aligned_ptr;
}

int thread_create(void (*start_routine)(void*,void*), void *arg1, void*arg2)
{
  int pid;
  // Stack of size 
  void* aligned_stack = page_aligned(PGSIZE + PGSIZE);
  if (aligned_stack == 0) {
    printf(1, "Error in malloc");
    return -1;
  }

  pid = clone(start_routine, arg1, arg2, aligned_stack);
  if (pid == -1) {
    void* original_ptr = ((void **)aligned_stack)[-1];
    free(original_ptr); 
    return -1;
  }
  // TODO: implement this for Assignment 4
  return pid; 
}


int thread_join()
{
  void* aligned_stack;

  int pid = join(&aligned_stack);
  if (pid == -1) {
    return -1;
  }
  void* original_ptr = ((void **)aligned_stack)[-1];
  free(original_ptr);
  return pid;

  // TODO: implement this for Assignment 4
  return -1; 
}

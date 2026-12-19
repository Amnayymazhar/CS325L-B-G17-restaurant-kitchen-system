#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int
main(void)
{
  uint64 before = getsyscount();

  getpid();
  getpid();
  getpid();

  uint64 after = getsyscount();
  printf("syscalltest: before=%lu after=%lu\n", before, after);
  if(after < before + 4){
    printf("syscalltest: FAIL\n");
    exit(1);
  }

  printf("syscalltest: OK\n");
  exit(0);
}

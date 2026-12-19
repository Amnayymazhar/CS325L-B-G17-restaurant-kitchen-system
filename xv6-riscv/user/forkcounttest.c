#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int
main(void)
{
  uint64 before = getforkcount();
  int pid = fork();

  if(pid < 0){
    printf("forkcounttest: fork failed\n");
    exit(1);
  }

  if(pid == 0){
    exit(0);
  }

  wait(0);
  uint64 after = getforkcount();
  printf("forkcounttest: before=%lu after=%lu\n", before, after);
  if(after < before + 1){
    printf("forkcounttest: FAIL\n");
    exit(1);
  }

  printf("forkcounttest: OK\n");
  exit(0);
}

#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int
main(void)
{
  int before = getschedcount();

  for(int i = 0; i < 5; i++)
    pause(2);

  int after = getschedcount();
  printf("schedtest: before=%d after=%d\n", before, after);
  if(after <= before){
    printf("schedtest: FAIL\n");
    exit(1);
  }

  printf("schedtest: OK\n");
  exit(0);
}

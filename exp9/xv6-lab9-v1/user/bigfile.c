#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/fcntl.h"

#define BSIZE 1024

void
bigfile(void)
{
  char buf[BSIZE];
  int fd;
  int i;
  int N = 65803; // MAXFILE

  printf("bigfile test\n");

  unlink("bigfile");
  fd = open("bigfile", O_CREATE | O_RDWR);
  if(fd < 0){
    printf("cannot create bigfile\n");
    exit(1);
  }

  for(i = 0; i < N; i++){
    memset(buf, i, BSIZE);
    if(write(fd, buf, BSIZE) != BSIZE){
      printf("bigfile: write failed\n");
      exit(1);
    }
  }

  close(fd);

  fd = open("bigfile", 0);
  if(fd < 0){
    printf("cannot open bigfile\n");
    exit(1);
  }

  for(i = 0; i < N; i++){
    if(read(fd, buf, BSIZE) != BSIZE){
      printf("bigfile: read failed %d\n", i);
      exit(1);
    }
    for(int j = 0; j < BSIZE; j++){
      if(buf[j] != (i & 0xFF)){
        printf("bigfile: data mismatch at block %d\n", i);
        exit(1);
      }
    }
  }

  close(fd);
  unlink("bigfile");

  printf("bigfile done; ok\n");
}

int
main(int argc, char *argv[])
{
  bigfile();
  exit(0);
}

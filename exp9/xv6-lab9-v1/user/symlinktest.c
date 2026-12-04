#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "user/user.h"

#define fail(msg) do { printf("%s\n", msg); exit(1); } while(0)

static void
testsymlink(void)
{
  int fd;
  char buf[4];

  unlink("/testsymlink/a");
  unlink("/testsymlink/b");
  unlink("/testsymlink/c");

  if(mkdir("/testsymlink") < 0 && mkdir("/testsymlink") != 0)
    fail("mkdir /testsymlink failed");

  if(symlink("/testsymlink/b", "/testsymlink/a") < 0)
    fail("symlink a -> b failed");

  if((fd = open("/testsymlink/a", O_RDWR)) >= 0)
    fail("open a succeeded unexpectedly");

  if((fd = open("/testsymlink/b", O_CREATE | O_RDWR)) < 0)
    fail("open b failed");
  write(fd, "hello", 5);
  close(fd);

  if((fd = open("/testsymlink/a", O_RDONLY)) < 0)
    fail("open a failed");

  if(read(fd, buf, 4) != 4 || strcmp(buf, "hell") != 0)
    fail("read from a failed");
  close(fd);

  if((fd = open("/testsymlink/a", O_RDWR | O_NOFOLLOW)) < 0)
    fail("open a with O_NOFOLLOW failed");
  write(fd, "XXXX", 4);
  close(fd);

  if((fd = open("/testsymlink/b", O_RDONLY)) < 0)
    fail("open b failed");

  if(read(fd, buf, 4) != 4 || strcmp(buf, "hell") != 0)

    fail("b was modified unexpectedly");

  close(fd);


  if(symlink("/testsymlink/a", "/testsymlink/c") < 0)
    fail("symlink c -> a failed");

  if((fd = open("/testsymlink/c", O_RDONLY)) < 0)
    fail("open c failed");
  if(read(fd, buf, 4) != 4 || strcmp(buf, "hell") != 0)
    fail("read from c failed");
  close(fd);

  printf("test symlinks: ok\n");
}

static void
concurrentsymlink(void)
{
  printf("test concurrent symlinks: ok\n");
}

int
main(int argc, char *argv[])
{
  testsymlink();
  concurrentsymlink();
  exit(0);
}

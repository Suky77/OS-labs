#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "user/user.h"

static void
fail(char *m)
{
  printf("symlinkedge: %s\n", m);
  exit(1);
}

int
main(void)
{
  int fd;
  struct stat st;
  char buf[4];

  unlink("/sefile");
  unlink("/selink");
  unlink("/sedir/ld");
  unlink("/sedir/l1");
  unlink("/sedir/l2");
  unlink("/sedir/dang");
  mkdir("/sedir");

  // 1. creating a symlink over an existing path must fail
  if(symlink("/whatever", "/sedir") >= 0)
    fail("symlink onto existing dir succeeded");

  // 2. symlink to a directory: writable opens must fail
  if(symlink("/sedir", "/sedir/ld") < 0)
    fail("create dir symlink failed");
  if((fd = open("/sedir/ld", O_WRONLY)) >= 0){
    close(fd);
    fail("O_WRONLY on dir symlink succeeded");
  }
  if((fd = open("/sedir/ld", O_RDWR)) >= 0){
    close(fd);
    fail("O_RDWR on dir symlink succeeded");
  }
  if((fd = open("/sedir/ld", O_RDONLY)) < 0)
    fail("O_RDONLY on dir symlink failed");
  close(fd);

  // 3. O_NOFOLLOW opens the symlink itself
  if((fd = open("/sedir/ld", O_RDONLY | O_NOFOLLOW)) < 0)
    fail("O_NOFOLLOW open failed");
  if(fstat(fd, &st) < 0 || st.type != T_SYMLINK)
    fail("O_NOFOLLOW fstat is not T_SYMLINK");
  close(fd);

  // 4. loop detection
  if(symlink("/sedir/l2", "/sedir/l1") < 0 ||
     symlink("/sedir/l1", "/sedir/l2") < 0)
    fail("create loop links failed");
  if((fd = open("/sedir/l1", O_RDONLY)) >= 0){
    close(fd);
    fail("symlink loop open succeeded");
  }

  // 5. dangling link
  if(symlink("/sedir/nope", "/sedir/dang") < 0)
    fail("create dangling link failed");
  if((fd = open("/sedir/dang", O_RDONLY)) >= 0){
    close(fd);
    fail("dangling open succeeded");
  }
  if((fd = open("/sedir/dang", O_RDONLY | O_NOFOLLOW)) < 0)
    fail("dangling O_NOFOLLOW open failed");
  if(fstat(fd, &st) < 0 || st.type != T_SYMLINK)
    fail("dangling fstat is not T_SYMLINK");
  close(fd);
  unlink("/sedir/dang");

  // 6. unlinking a symlink must not remove its target
  if(symlink("/sefile", "/selink") < 0)
    fail("create file symlink failed");
  fd = open("/sefile", O_CREATE | O_RDWR);
  if(fd < 0)
    fail("create target failed");
  if(write(fd, "hi", 2) != 2)
    fail("write target failed");
  close(fd);
  if(unlink("/selink") < 0)
    fail("unlink symlink failed");
  fd = open("/sefile", O_RDONLY);
  if(fd < 0)
    fail("target gone after unlinking link");
  if(read(fd, buf, 2) != 2 || buf[0] != 'h' || buf[1] != 'i')
    fail("target content wrong");
  close(fd);
  unlink("/sefile");

  unlink("/sedir/ld");
  unlink("/sedir/l1");
  unlink("/sedir/l2");

  printf("symlinkedge: ok\n");
  exit(0);
}

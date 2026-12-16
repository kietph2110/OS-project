#include "kernel/types.h"
#include "user/user.h"

// Runs the project's tests one after another and reports which ones
// failed. Also checks that the whole run leaks no free page and no
// inode. Exits with the number of failed checks.
//
// usage: projecttests [stress]
// With stress, only the concurrency tests run, REPEAT times each.

#define REPEAT 10

char *tests[] = {
  "futexstub",     "shmtest",   "usynctest",   "mutexcounter",
  "semaphoretest", "condtest",  "barriertest", "bbuftest",
  "philotest",     "usyncleak", "futexstress", "rwlocktest",
};

char *stresstests[] = {
  "mutexcounter", "semaphoretest", "condtest",    "barriertest",
  "bbuftest",     "philotest",     "futexstress", "rwlocktest",
};

#define NELEM(a) ((int)(sizeof(a) / sizeof((a)[0])))

// Runs one test in a child process and returns its exit status.
int
run(char *name)
{
  char *argv[] = {name, 0};
  int pid, status;

  pid = fork();
  if (pid < 0) {
    printf("projecttests: fork failed\n");
    return -1;
  }
  if (pid == 0) {
    exec(name, argv);
    printf("projecttests: exec %s failed\n", name);
    exit(1);
  }
  status = -1;
  wait(&status);
  return status;
}

// Prints PASS or FAIL for one leak check and returns 1 on failure.
int
leakcheck(char *what, int before, int after)
{
  if (before == after) {
    printf("=== leak %s: PASS (%d free)\n", what, after);
    return 0;
  }
  printf("=== leak %s: FAIL (%d free before, %d after)\n", what, before, after);
  return 1;
}

int
main(int argc, char *argv[])
{
  char **list = tests;
  int n = NELEM(tests), repeat = 1;
  int fails = 0, pages, inodes;

  if (argc > 1) {
    if (argc > 2 || strcmp(argv[1], "stress") != 0) {
      printf("usage: projecttests [stress]\n");
      exit(1);
    }
    list = stresstests;
    n = NELEM(stresstests);
    repeat = REPEAT;
  }

  pages = freepages();
  inodes = freeinodes();

  for (int i = 0; i < n; i++) {
    int ok = 0;

    for (int r = 0; r < repeat; r++) {
      printf("=== %s (run %d/%d)\n", list[i], r + 1, repeat);
      if (run(list[i]) == 0)
        ok++;
    }
    if (ok == repeat) {
      printf("=== %s: PASS %d/%d\n", list[i], ok, repeat);
    } else {
      printf("=== %s: FAIL %d/%d\n", list[i], ok, repeat);
      fails++;
    }
  }

  fails += leakcheck("pages", pages, freepages());
  fails += leakcheck("inodes", inodes, freeinodes());

  // The two leak checks count as cases too.
  if (fails == 0)
    printf("projecttests: ALL PASS\n");
  else
    printf("projecttests: %d of %d FAIL\n", fails, n + 2);
  exit(fails);
}

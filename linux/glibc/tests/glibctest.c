/* Checks of the C33 glibc port's own code: start-up, ld.so, setjmp,
   TLS, clone, vfork, signals, cancellation, the ucontext functions and
   the system call layer. Each check prints a line; the last line is "GLIBC PASS" when
   every check passed.

   Built as a PIE linked to ld-linux-c33mmu.so.1, and with -static
   (STATIC_TEST), which leaves out dlopen.  */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

extern char **environ;

static int failures;

static void
check (int ok, const char *what)
{
  printf ("%s: %s\n", ok ? "ok" : "FAIL", what);
  if (!ok)
    failures++;
}

/* printf and strtod run glibc's own multi-precision code on the soft
   floating point.  */
static void
test_float (void)
{
  char buf[64];
  volatile double third = 1.0 / 3.0;
  snprintf (buf, sizeof buf, "%.10f %g %e", third, 1e300 * 10, 6.02214076e23);
  check (strcmp (buf, "0.3333333333 1e+301 6.022141e+23") == 0, buf);
  check (strtod ("2.718281828459045", NULL) == 2.718281828459045, "strtod");
  volatile double two = 2.0;
  check (fabs (sqrt (two) - 1.4142135623730951) < 1e-15, "sqrt");
}

static void
test_malloc (void)
{
  /* Past the mmap threshold, and many small blocks.  */
  char *big = malloc (1 << 20);
  memset (big, 0x5a, 1 << 20);
  void *small[1000];
  for (int i = 0; i < 1000; i++)
    small[i] = malloc (i + 1);
  int ok = big[(1 << 20) - 1] == 0x5a;
  for (int i = 0; i < 1000; i++)
    free (small[i]);
  free (big);
  check (ok, "malloc");
}

static jmp_buf jb;
static sigjmp_buf sjb;

static void __attribute__ ((noinline))
jump (int v)
{
  longjmp (jb, v);
}

static void
test_setjmp (void)
{
  volatile int count = 0;
  int r = setjmp (jb);
  if (r == 0)
    jump (0);
  count++;
  check (r == 1 && count == 1, "longjmp with 0 returns 1");

  sigset_t set, now;
  sigemptyset (&set);
  sigaddset (&set, SIGUSR2);
  if (sigsetjmp (sjb, 1) == 0)
    {
      sigprocmask (SIG_BLOCK, &set, NULL);
      siglongjmp (sjb, 7);
    }
  sigprocmask (SIG_BLOCK, NULL, &now);
  check (!sigismember (&now, SIGUSR2), "siglongjmp restores the mask");
}

static __thread int tls_counter = 42;
static __thread char tls_buf[100];

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static long shared;
static int started;

static void *
worker (void *arg)
{
  long id = (long) arg;
  int ok = tls_counter == 42;
  tls_counter = (int) id;
  snprintf (tls_buf, sizeof tls_buf, "thread %ld", id);
  pthread_mutex_lock (&lock);
  started++;
  pthread_cond_broadcast (&cond);
  pthread_mutex_unlock (&lock);
  for (int i = 0; i < 10000; i++)
    {
      pthread_mutex_lock (&lock);
      shared++;
      pthread_mutex_unlock (&lock);
    }
  char want[32];
  snprintf (want, sizeof want, "thread %ld", id);
  ok = ok && tls_counter == id && strcmp (tls_buf, want) == 0
       && pthread_self () != 0;
  return (void *) (long) ok;
}

static void
test_threads (void)
{
  pthread_t t[4];
  tls_counter = 7;
  for (long i = 0; i < 4; i++)
    pthread_create (&t[i], NULL, worker, (void *) (i + 100));
  pthread_mutex_lock (&lock);
  while (started < 4)
    pthread_cond_wait (&cond, &lock);
  pthread_mutex_unlock (&lock);
  int ok = 1;
  for (int i = 0; i < 4; i++)
    {
      void *r;
      pthread_join (t[i], &r);
      ok = ok && r == (void *) 1L;
    }
  check (ok && shared == 40000 && tls_counter == 7, "threads, TLS, mutex");
}

static int cleanup_ran;
static int cancel_pipe[2];

static void
cleanup (void *arg)
{
  cleanup_ran = arg == &cleanup_ran;
}

static void *
blocked_reader (void *arg)
{
  char c;
  pthread_cleanup_push (cleanup, &cleanup_ran);
  read (cancel_pipe[0], &c, 1);
  pthread_cleanup_pop (0);
  return arg;
}

/* Cancellation in a blocking read: the cancellation signal arrives with
   the PC between the labels around the int 0 of __syscall_cancel_arch,
   and the cleanup handler is run by the unwinder of libgcc_s, through
   the signal frame.  */
static void
test_cancel (void)
{
  pthread_t t;
  void *r;
  pipe (cancel_pipe);
  pthread_create (&t, NULL, blocked_reader, NULL);
  struct timespec ts = { 0, 20000000 };
  nanosleep (&ts, NULL);
  pthread_cancel (t);
  pthread_join (t, &r);
  check (r == PTHREAD_CANCELED && cleanup_ran, "pthread_cancel in read");
}

static volatile sig_atomic_t got_signal;
static volatile unsigned long signal_pc;

static void
handler (int sig, siginfo_t *info, void *ctx)
{
  ucontext_t *uc = ctx;
  got_signal = sig == SIGUSR1 && info->si_signo == SIGUSR1;
  signal_pc = uc->uc_mcontext.pc;
}

static void
test_signals (void)
{
  struct sigaction sa = { 0 };
  sa.sa_sigaction = handler;
  sa.sa_flags = SA_SIGINFO;
  sigaction (SIGUSR1, &sa, NULL);
  raise (SIGUSR1);
  check (got_signal && signal_pc != 0, "SA_SIGINFO handler and ucontext");

  struct timespec ts = { 0, 1000000 };
  check (nanosleep (&ts, NULL) == 0, "nanosleep");
  struct timespec now;
  check (clock_gettime (CLOCK_REALTIME, &now) == 0 && now.tv_sec > 0,
	 "clock_gettime");
}

static void
test_processes (void)
{
  pid_t pid = fork ();
  if (pid == 0)
    _exit (23);
  int status;
  waitpid (pid, &status, 0);
  check (WIFEXITED (status) && WEXITSTATUS (status) == 23, "fork");

  volatile int touched = 0;
  pid = vfork ();
  if (pid == 0)
    {
      touched = 1;
      _exit (24);
    }
  waitpid (pid, &status, 0);
  check (WIFEXITED (status) && WEXITSTATUS (status) == 24 && touched,
	 "vfork");

  char *argv[] = { "sh", "-c", "exit 25", NULL };
  int r = posix_spawn (&pid, "/bin/sh", NULL, NULL, argv, environ);
  waitpid (pid, &status, 0);
  check (r == 0 && WIFEXITED (status) && WEXITSTATUS (status) == 25,
	 "posix_spawn");

  check (syscall (SYS_getpid) == getpid (), "syscall()");
  errno = 0;
  check (open ("/nonexistent", O_RDONLY) == -1 && errno == ENOENT, "errno");
}

static ucontext_t main_ctx, func_ctx;
static long ctx_sum;

static void
ctx_func (int a, int b, int c, int d, int e, int f)
{
  ctx_sum = a + 10 * b + 100 * c + 1000 * d + 10000 * e + 100000 * f;
  swapcontext (&func_ctx, &main_ctx);
  ctx_sum++;
}

static void
test_ucontext (void)
{
  static char stack[16384];
  getcontext (&func_ctx);
  func_ctx.uc_stack.ss_sp = stack;
  func_ctx.uc_stack.ss_size = sizeof stack;
  func_ctx.uc_link = &main_ctx;
  makecontext (&func_ctx, (void (*) (void)) ctx_func, 6, 1, 2, 3, 4, 5, 6);
  swapcontext (&main_ctx, &func_ctx);
  int first = ctx_sum == 654321;
  /* Back into ctx_func, which returns through uc_link.  */
  swapcontext (&main_ctx, &func_ctx);
  check (first && ctx_sum == 654322, "makecontext, swapcontext, uc_link");
}

static void
test_dlopen (void)
{
#ifndef STATIC_TEST
  void *h = dlopen ("libm.so.6", RTLD_NOW);
  double (*f) (double) = h ? (double (*) (double)) dlsym (h, "cos") : NULL;
  check (f != NULL && f (0.0) == 1.0, "dlopen and dlsym");
  if (h)
    dlclose (h);
#endif
}

static int
compare (const void *a, const void *b)
{
  return *(const int *) a - *(const int *) b;
}

int
main (int argc, char **argv)
{
  check (argc >= 1 && argv[argc] == NULL && environ != NULL, "argv, environ");
  int v[] = { 5, 3, 9, 1 };
  qsort (v, 4, sizeof v[0], compare);
  check (v[0] == 1 && v[3] == 9, "qsort");
  test_float ();
  test_malloc ();
  test_setjmp ();
  test_threads ();
  test_cancel ();
  test_signals ();
  test_processes ();
  test_ucontext ();
  test_dlopen ();
  if (failures == 0)
    puts ("GLIBC PASS");
  else
    printf ("GLIBC FAIL: %d\n", failures);
  return failures != 0;
}

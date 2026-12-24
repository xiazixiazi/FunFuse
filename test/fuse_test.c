/*
 * FuncFuse v3.1 functional test.
 *
 * The helpers are deliberately kept out of line (`noinline`) so that the
 * fusion pass sees them as separate functions and pairs them. Between them
 * they cover the main features of the pass:
 *
 *   - integer parameter sharing, including width adaptation (int/long)
 *   - floating-point parameter sharing (float/double)
 *   - pointer parameter sharing
 *   - void / non-void return-value unification
 *   - struct return-value unification
 *   - variadic functions with local linkage and direct calls
 *   - local stack-slot sharing (the volatile arrays keep real allocas)
 *
 * The program is deterministic. `test/run_test.sh` builds it twice — one
 * baseline bitcode and one fused bitcode — runs both, and compares the
 * output and exit status. Any semantic change introduced by fusion makes
 * the test fail.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define NOINLINE __attribute__((noinline))

/* Volatile inputs: the optimizer must not constant-fold the calls away, so
 * every helper survives -O2 as a real function that the pass can fuse. */
static volatile int g_a = 3, g_b = 4;
static volatile long g_la = 5000000000L, g_lb = 123456789L, g_hi = 9000000000L;
static volatile float g_fa = 1.5f, g_fb = 4.0f;
static volatile double g_da = 2.5, g_db = 4.0;
static volatile int g_which = 1;
static volatile int g_n = 4;
static volatile int g_v1 = 1, g_v2 = 2, g_v3 = 3, g_v4 = 4;
static volatile int g_seed = 5, g_flag = 42;

/* --- integer parameters (i32 / i64 sharing) --------------------------- */
static NOINLINE int add_ints(int a, int b) { return a + b; }
static NOINLINE long add_longs(long a, long b) { return a + b; }

/* --- floating-point parameters (float / double sharing) --------------- */
static NOINLINE double scale_floats(float a, float b) {
  return (double)a * (double)b;
}
static NOINLINE double scale_doubles(double a, double b) { return a * b; }

/* --- pointer parameters ----------------------------------------------- */
static NOINLINE const char *pick(const char *a, const char *b, int which) {
  return which ? a : b;
}

/* --- void / non-void return unification ------------------------------- */
static NOINLINE void store_flag(int *p, int v) { *p = v; }

/* --- struct return unification ---------------------------------------- */
struct pair {
  int lo;
  long hi;
};

static NOINLINE struct pair make_pair(int a, long b) {
  struct pair p;
  p.lo = a;
  p.hi = b;
  return p;
}

/* --- variadic function (local linkage, direct calls) ------------------ */
static NOINLINE int sum_vararg(int n, ...) {
  va_list ap;
  int s = 0;
  va_start(ap, n);
  for (int i = 0; i < n; ++i)
    s += va_arg(ap, int);
  va_end(ap);
  return s;
}

/* --- local stack slots (volatile keeps the allocas alive) ------------- */
static NOINLINE long local_buf_sum(int seed) {
  volatile long tmp[4];
  long s = 0;
  for (int i = 0; i < 4; ++i)
    tmp[i] = (long)seed * (i + 1);
  for (int i = 0; i < 4; ++i)
    s += tmp[i];
  return s;
}

static NOINLINE long local_buf_mix(int seed) {
  volatile long tmp[4];
  long s = 0;
  for (int i = 0; i < 4; ++i)
    tmp[i] = (long)seed + (long)i * i;
  for (int i = 0; i < 4; ++i)
    s = s * 3 + tmp[i];
  return s;
}

int main(void) {
  int fails = 0;

  int a = add_ints(g_a, g_b);
  long b = add_longs(g_la, g_lb);
  double c = scale_floats(g_fa, g_fb);
  double d = scale_doubles(g_da, g_db);
  const char *e = pick("alpha", "beta", g_which);
  struct pair f = make_pair(g_a, g_hi);
  int g = sum_vararg(g_n, g_v1, g_v2, g_v3, g_v4);
  long h = local_buf_sum(g_seed);
  long i = local_buf_mix(g_seed);
  int flag = 0;
  store_flag(&flag, g_flag);

  printf("add_ints=%d\n", a);
  printf("add_longs=%ld\n", b);
  printf("scale_floats=%.1f\n", c);
  printf("scale_doubles=%.1f\n", d);
  printf("pick=%s\n", e);
  printf("make_pair=%d,%ld\n", f.lo, f.hi);
  printf("sum_vararg=%d\n", g);
  printf("local_buf_sum=%ld\n", h);
  printf("local_buf_mix=%ld\n", i);
  printf("flag=%d\n", flag);

  long checksum = (long)a + b + (long)c + (long)d + (long)strlen(e) +
                  (long)f.lo + f.hi + (long)g + h + i + (long)flag;
  printf("checksum=%ld\n", checksum);

  if (a != 7) ++fails;
  if (b != 5123456789L) ++fails;
  if (c != 6.0) ++fails;
  if (d != 10.0) ++fails;
  if (strcmp(e, "alpha") != 0) ++fails;
  if (f.lo != 3 || f.hi != 9000000000L) ++fails;
  if (g != 10) ++fails;
  if (h != 50) ++fails;  /* 5*(1+2+3+4) */
  if (i != 230) ++fails; /* tmp = 5,6,9,14 -> ((5*3+6)*3+9)*3+14 */
  if (flag != 42) ++fails;

  printf("self_check=%s\n", fails ? "FAIL" : "OK");
  return fails ? 1 : 0;
}

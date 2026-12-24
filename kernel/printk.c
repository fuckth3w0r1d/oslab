//
// formatted console output -- printk, panic.
//

#include <stdarg.h>

#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "memlayout.h"
#include "riscv.h"
#include "defs.h"
#include "proc.h"

volatile int panicking = 0; // printing a panic message
volatile int panicked = 0;  // spinning forever at end of a panic

// lock to avoid interleaving concurrent printk's.
static struct {
  struct spinlock lock;
} pr;

static char digits[] = "0123456789abcdef";

static void
printint(long long xx, int base, int sign)
{
  char buf[20];
  int i;
  unsigned long long x;

  if (sign && (sign = (xx < 0)))
    x = -xx;
  else
    x = xx;

  i = 0;
  do {
    buf[i++] = digits[x % base];
  } while ((x /= base) != 0);

  if (sign)
    buf[i++] = '-';

  while (--i >= 0)
    consputc(buf[i]);
}

static void
printptr(uint64 x)
{
  int i;
  consputc('0');
  consputc('x');
  for (i = 0; i < (sizeof(uint64) * 2); i++, x <<= 4)
    consputc(digits[x >> (sizeof(uint64) * 8 - 4)]);
}

// Print to the console.
int
printk(char *fmt, ...)
{
  va_list ap;
  int i, cx, c0, c1, c2;
  char *s;

  if (panicking == 0)
    acquire(&pr.lock);

  va_start(ap, fmt);
  for (i = 0; (cx = fmt[i] & 0xff) != 0; i++) {
    if (cx != '%') {
      consputc(cx);
      continue;
    }
    i++;
    c0 = fmt[i + 0] & 0xff;
    c1 = c2 = 0;
    if (c0)
      c1 = fmt[i + 1] & 0xff;
    if (c1)
      c2 = fmt[i + 2] & 0xff;
    if (c0 == 'd') {
      printint(va_arg(ap, int), 10, 1);
    } else if (c0 == 'l' && c1 == 'd') {
      printint(va_arg(ap, uint64), 10, 1);
      i += 1;
    } else if (c0 == 'l' && c1 == 'l' && c2 == 'd') {
      printint(va_arg(ap, uint64), 10, 1);
      i += 2;
    } else if (c0 == 'u') {
      printint(va_arg(ap, uint32), 10, 0);
    } else if (c0 == 'l' && c1 == 'u') {
      printint(va_arg(ap, uint64), 10, 0);
      i += 1;
    } else if (c0 == 'l' && c1 == 'l' && c2 == 'u') {
      printint(va_arg(ap, uint64), 10, 0);
      i += 2;
    } else if (c0 == 'x') {
      printint(va_arg(ap, uint32), 16, 0);
    } else if (c0 == 'l' && c1 == 'x') {
      printint(va_arg(ap, uint64), 16, 0);
      i += 1;
    } else if (c0 == 'l' && c1 == 'l' && c2 == 'x') {
      printint(va_arg(ap, uint64), 16, 0);
      i += 2;
    } else if (c0 == 'p') {
      printptr(va_arg(ap, uint64));
    } else if (c0 == 'c') {
      consputc(va_arg(ap, uint));
    } else if (c0 == 's') {
      if ((s = va_arg(ap, char *)) == 0)
        s = "(null)";
      for (; *s; s++)
        consputc(*s);
    } else if (c0 == '%') {
      consputc('%');
    } else if (c0 == 0) {
      break;
    } else {
      // Print unknown % sequence to draw attention.
      consputc('%');
      consputc(c0);
    }
  }
  va_end(ap);

  if (panicking == 0)
    release(&pr.lock);

  return 0;
}

// 沿着保存在栈帧里的返回地址链向上回溯，打印调用者地址。
// 每一帧的布局为 [s0 保存值][ra 保存值]，所以 ra 在 fp-8，上一帧 fp 在 fp-16。
void
backtrace(void)
{
  uint64 fp = r_fp();
  uint64 base = PGROUNDDOWN(fp);
  uint64 top = base + PGSIZE;
  int depth = 0;

  printk("backtrace:\n");
  while (fp >= base + 16 && fp < top && (fp & 7) == 0 && depth < 64) {
    printk("%p\n", (void *)*(uint64 *)(fp - 8));
    uint64 next_fp = *(uint64 *)(fp - 16);
    if (next_fp <= fp)
      break;
    fp = next_fp;
    depth++;
  }
}

void
panic(char *s)
{
  panicking = 1;
  printk("panic: ");
  printk("%s\n", s);
  backtrace();
  panicked = 1; // freeze uart output from other CPUs
  for (;;)
    ;
}

static struct {
  struct spinlock lock;
  uint32 key[8];
  uint32 ctr;
  uint64 buf[4];
  int idx;
  int seeded;
} rng;

static uint64 rng_entropy;

static inline uint32
rotl32(uint32 v, int n)
{
  return (v << n) | (v >> (32 - n));
}

#define QR(a, b, c, d)                                                         \
  do {                                                                         \
    a += b; d ^= a; d = rotl32(d, 16);                                         \
    c += d; b ^= c; b = rotl32(b, 12);                                         \
    a += b; d ^= a; d = rotl32(d, 8);                                          \
    c += d; b ^= c; b = rotl32(b, 7);                                          \
  } while (0)

static void
chacha20_block(uint32 out[16], const uint32 key[8], uint32 ctr, uint32 n0,
               uint32 n1, uint32 n2)
{
  uint32 s[16] = {
    0x61707865, 0x3320646e, 0x79622d32, 0x6b206574,
    key[0],     key[1],     key[2],     key[3],
    key[4],     key[5],     key[6],     key[7],
    ctr,        n0,         n1,         n2,
  };
  uint32 x[16];
  for (int i = 0; i < 16; i++)
    x[i] = s[i];
  for (int i = 0; i < 10; i++) {
    QR(x[0], x[4], x[8],  x[12]);
    QR(x[1], x[5], x[9],  x[13]);
    QR(x[2], x[6], x[10], x[14]);
    QR(x[3], x[7], x[11], x[15]);
    QR(x[0], x[5], x[10], x[15]);
    QR(x[1], x[6], x[11], x[12]);
    QR(x[2], x[7], x[8],  x[13]);
    QR(x[3], x[4], x[9],  x[14]);
  }
  for (int i = 0; i < 16; i++)
    out[i] = x[i] + s[i];
}

#undef QR

void
printkinit(void)
{
  initlock(&pr.lock, "pr");
  initlock(&rng.lock, "rng");
}

void
krand_mix(uint64 x)
{
  uint64 mix = x ^ (r_time() * 0x9e3779b97f4a7c15ULL);
  __atomic_fetch_xor(&rng_entropy, mix, __ATOMIC_RELAXED);
  __atomic_fetch_add(&rng_entropy, (mix << 17) | (mix >> 47), __ATOMIC_RELAXED);
}

uint64
krand64(void)
{
  acquire(&rng.lock);
  uint64 ent = __atomic_exchange_n(&rng_entropy, 0, __ATOMIC_ACQ_REL);
  if (!rng.seeded || ent != 0 || rng.idx >= 4) {
    uint64 t = r_time();
    if (!rng.seeded) {
      rng.key[0] = (uint32)t ^ 0x243f6a88U;
      rng.key[1] = (uint32)(t >> 32) ^ 0x85a308d3U;
      rng.key[2] = (uint32)ent ^ 0x13198a2eU;
      rng.key[3] = (uint32)(ent >> 32) ^ 0x03707344U;
      rng.key[4] = (uint32)(uint64)&rng ^ 0xa4093822U;
      rng.key[5] = (uint32)((uint64)&rng >> 32) ^ 0x299f31d0U;
      rng.key[6] = (uint32)cpuid() ^ 0x082efa98U;
      rng.key[7] = (uint32)(t >> 7) ^ 0xec4e6c89U;
      rng.seeded = 1;
    } else if (ent != 0) {
      rng.key[0] ^= (uint32)ent;
      rng.key[1] ^= (uint32)(ent >> 32);
      rng.key[2] ^= (uint32)t;
      rng.key[3] ^= (uint32)(t >> 32);
    }
    uint32 blk[16];
    chacha20_block(blk, rng.key, ++rng.ctr, (uint32)t, (uint32)(t >> 32),
                   (uint32)ent);
    for (int i = 0; i < 8; i++)
      rng.key[i] = blk[i];
    for (int i = 0; i < 4; i++)
      rng.buf[i] = ((uint64)blk[8 + 2 * i]) |
                   ((uint64)blk[9 + 2 * i] << 32);
    memset(blk, 0, sizeof(blk));
    rng.idx = 0;
  }
  uint64 r = rng.buf[rng.idx];
  rng.buf[rng.idx++] = 0;
  release(&rng.lock);
  return r;
}

uint64 __stack_chk_guard = 0x7162534435261700ULL;

void __attribute__((noreturn, no_stack_protector))
__stack_chk_fail(void)
{
  panic("kernel stack smashing detected");
}

// SPDX-License-Identifier: GPL-3.0-only
// qemu-arm guest for devkitARM. Only the host supplies the seed and console.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "port/entropy.h"

int system_call(int nr, int fd, void *p, unsigned n)
{
    register int r0 asm("r0")=fd;
    register void *r1 asm("r1")=p;
    register unsigned r2 asm("r2")=n;
    register int r7 asm("r7")=nr;
    asm volatile("svc 0" : "+r"(r0) : "r"(r1),"r"(r2),"r"(r7) : "memory","cc");
    return r0;
}

__attribute__((noreturn)) void _exit(int code)
{
    system_call(1,code,NULL,0);
    __builtin_unreachable();
}
int _write(int fd, const void *src, size_t n) { return system_call(4,fd,(void *)src,n); }
void *_sbrk(ptrdiff_t inc)
{
    static _Alignas(8) uint8_t heap[2*1024*1024];
    static size_t used;
    if (inc < -(ptrdiff_t)used || inc>(ptrdiff_t)(sizeof(heap)-used)) return (void *)-1;
    void *out=heap+used;
    used+=inc;
    return out;
}

int main(void);
int testMain(void)
{
    uint8_t seed[64];
    if (system_call(384,(int)(uintptr_t)seed,(void *)sizeof(seed),0)!=sizeof(seed)) return 21;
    if (wifi_entropy_begin(seed)) return 22;
    int rc=main();
    wifi_entropy_end();
    return rc;
}

struct _reent;
void *_sbrk_r(struct _reent *r, ptrdiff_t n) { (void)r; return _sbrk(n); }
int _write_r(struct _reent *r, int fd, const void *p, size_t n)
{
    (void)r;
    return _write(fd,p,n);
}

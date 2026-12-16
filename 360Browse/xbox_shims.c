// Small stand-ins for C library system calls the Xbox toolchain does not provide.
#include <string.h>
#include <sys/times.h>

// newlib's clock() calls this. We report no CPU time, which is harmless for the player.
clock_t times(struct tms *buf)
{
    if (buf)
        memset(buf, 0, sizeof *buf);
    return 0;
}

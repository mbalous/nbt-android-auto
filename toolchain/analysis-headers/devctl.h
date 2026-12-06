#ifndef NBT_ANALYSIS_DEVCTL_H
#define NBT_ANALYSIS_DEVCTL_H

#include <sys/neutrino.h>

extern "C" int devctlv(int, int, int, int, const iov_t*, iov_t*, int*);

#endif

#ifndef NBT_ANALYSIS_NEUTRINO_H
#define NBT_ANALYSIS_NEUTRINO_H

struct iov_t { void* iov_base; unsigned iov_len; };
#define SETIOV(iov, ptr, len) do { (iov)->iov_base = (ptr); (iov)->iov_len = (len); } while (0)

#endif

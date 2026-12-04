/* Same-ABI control records between QNX test executables; NOT application wire. */
#ifndef P3_TIMEOUT_FIXTURE_H
#define P3_TIMEOUT_FIXTURE_H
#include <stdint.h>
#define T15_MAGIC 0x54313531u
enum { T15_READY=1, T15_HOLDING, T15_RESUMED, T15_CANCELLED, T15_FINAL };
typedef struct {
    uint32_t magic, kind;
    int32_t error, received, cancelled, stale_rc, late_ret, late_errno;
    uint64_t pending_rcvid;
} t15_record_t;
#endif

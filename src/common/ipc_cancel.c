/* Shared by the real broker and native fault-injection peer, not a host mock. */
#include <errno.h>
#include "ipc_native.h"
#ifdef __QNX__
int ipc_cancel_unblock(const struct _pulse *pulse)
{
    struct _msg_info info;
    rcvid_t rcvid;
    if (!pulse || pulse->code!=_PULSE_CODE_UNBLOCK) return EINVAL;
    rcvid=(rcvid_t)pulse->value.sival_long;
    if (rcvid<=0) return EINVAL;
    if (MsgInfo(rcvid,&info)==-1) return errno;
    if (!(info.flags&_NTO_MI_UNBLOCK_REQ)) return EAGAIN;
    /* -1 is valid only for an unblock request. It preserves the stored kernel
     * error for both a timer and signal; hardcoding ETIMEDOUT masks EINTR. */
    if (MsgError(rcvid,-1)==-1) return errno;
    return 0;
}
#endif

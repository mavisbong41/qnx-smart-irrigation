/* Raw 32-byte role keys; deployment creates them outside Git with mode 0600. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <openssl/crypto.h>
#include "ipc_protocol.h"

int ipc_load_key(const run_config_t *cfg, uint16_t role, uint8_t key[IPC_KEY_LEN])
{
    static const char *names[]={NULL,"edge.key","telemetry.key","test.key"};
    char path[IRR_PATH_MAX+32];
    struct stat st;
    uint8_t data[IPC_KEY_LEN+1];
    size_t used=0;
    int fd, rc=0, flags=O_RDONLY;
    if (!cfg || !key || role<1 || role>3) return EINVAL;
    memset(key,0,IPC_KEY_LEN);
    if (snprintf(path,sizeof path,"%s/%s",cfg->role_key_dir,names[role])>=(int)sizeof path)
        return ENAMETOOLONG;
#ifdef O_NOFOLLOW
    flags|=O_NOFOLLOW;
#endif
    fd=open(path,flags);
    if (fd<0) return errno;
    if (fstat(fd,&st)!=0) rc=errno;
    else if (!S_ISREG(st.st_mode)) rc=EACCES;
#ifdef __QNX__
    else if ((st.st_mode&077)!=0 || st.st_uid!=geteuid()) rc=EACCES;
#endif
    while (!rc && used<sizeof data) {
        ssize_t n=read(fd,data+used,sizeof data-used);
        if (n<0) { if(errno==EINTR) continue; rc=errno; break; }
        if (n==0) break;
        used+=(size_t)n;
    }
    if (close(fd)!=0 && !rc) rc=errno;
    if (!rc && used!=IPC_KEY_LEN) rc=EINVAL;
    if (!rc) memcpy(key,data,IPC_KEY_LEN);
    OPENSSL_cleanse(data,sizeof data);
    return rc;
}

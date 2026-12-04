/* Native process fixture exercises production ipc_request and cancellation code.
 * All synchronization is bounded; a hung fixture is killed, reaped and FAILed. */
#include "qnx_tests.h"
#ifdef __QNX__
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/dispatch.h>
#include <unistd.h>
#include "irrigation/rt.h"
#include "../../src/common/ipc_native.h"
#include "../../src/common/ipc_protocol.h"
#include "../p3/timeout_fixture.h"

extern char **environ;
static volatile sig_atomic_t t15_signal_seen;
static void t15_signal(int signo) { (void)signo; t15_signal_seen=1; }

static int read_record(int fd, unsigned kind, t15_record_t *record)
{
    size_t used=0;
    uint64_t deadline=mono_now_ns()+2000*IRR_NS_PER_MS;
    while (used<sizeof *record && mono_now_ns()<deadline) {
        struct pollfd p={fd,POLLIN,0};
        int rc=poll(&p,1,20);
        ssize_t n;
        if (rc<0) { if(errno==EINTR) continue; return errno; }
        if (!rc) continue;
        n=read(fd,(uint8_t *)record+used,sizeof *record-used);
        if (n<0) { if(errno==EINTR || errno==EAGAIN) continue; return errno; }
        if (!n) return EPIPE;
        used+=(size_t)n;
    }
    if (used!=sizeof *record) return ETIMEDOUT;
    if (record->magic!=T15_MAGIC || record->kind!=kind) return EPROTO;
    return record->error;
}

static int command(int fd, char value)
{
    ssize_t n;
    do { n=write(fd,&value,1); } while(n<0 && errno==EINTR);
    return n==1 ? 0 : (errno ? errno : EIO);
}

static int reap(pid_t pid, int *forced)
{
    int status=0;
    uint64_t end=mono_now_ns()+1000*IRR_NS_PER_MS;
    *forced=0;
    while (mono_now_ns()<end) {
        pid_t got=waitpid(pid,&status,WNOHANG);
        if (got==pid) return WIFEXITED(status) && WEXITSTATUS(status)==0 ? 0 : ECHILD;
        if (got==-1 && errno!=EINTR) return errno;
        mono_sleep_until(mono_now_ns()+5*IRR_NS_PER_MS);
    }
    *forced=1;
    (void)kill(pid,SIGKILL); /* only our posix_spawn child, never the real broker */
    while(waitpid(pid,&status,0)==-1 && errno==EINTR) { }
    return ETIMEDOUT;
}

static qt_verdict_t timeout_case(int scenario, char *out, size_t cap)
{
    run_config_t cfg;
    const char *path=getenv("IRR_P3_CONFIG"), *id=getenv("IRR_P3_RUN_ID");
    const char *mode=getenv("IRR_P3_MODE"), *exe=getenv("IRR_P3_TIMEOUT_PEER");
    char *args[]={"T15","--config",(char *)path,"--run-id",(char *)id,"--mode",(char *)mode};
    char name[96], scenario_text[8];
    char *peer_args[7];
    int ctl[2]={-1,-1}, data[2]={-1,-1}, rc=0, call_rc=-1, next_rc=-1, forced=0;
    int actions_ready=0, child_status=-1, pipe_action=0, usr_action=0, mask_saved=0;
    posix_spawn_file_actions_t actions;
    pid_t pid=-1;
    ipc_client_t *client=NULL;
    t15_record_t record={0}, cancelled={0}, final={0};
    struct sigaction sa, oldpipe, oldusr;
    sigset_t usr, oldmask;
    uint8_t reply[8];
    size_t n=99, next_n=99;
    uint64_t elapsed=0, start=0, timeout=0;
    const char *label=scenario==0 ? "SEND" : scenario==1 ? "REPLY" : "EINTR";
    const char *stage="configuration";
    if (!path || !id || !mode || !exe || access(exe,X_OK)) {
        snprintf(out,cap,"need IRR_P3_CONFIG/RUN_ID/MODE/TIMEOUT_PEER and deployed native fixture");
        return QT_BLOCKED;
    }
    rc=config_from_args(&cfg,7,args,out,cap);
    if (rc || cfg.mode==RUN_MODE_NORMAL) return QT_BLOCKED;
    timeout=(uint64_t)cfg.ipc_timeout_ms*IRR_NS_PER_MS;
    snprintf(name,sizeof name,"%s%ld.%d",IPC_TIMEOUT_PEER_PREFIX,(long)getpid(),scenario);
    snprintf(scenario_text,sizeof scenario_text,"%d",scenario);
    peer_args[0]=(char *)exe; peer_args[1]=name; peer_args[2]=cfg.config_path;
    peer_args[3]=cfg.run_id; peer_args[4]=(char *)run_mode_name(cfg.mode);
    peer_args[5]=scenario_text; peer_args[6]=NULL;
    memset(&sa,0,sizeof sa); sigemptyset(&sa.sa_mask); sa.sa_handler=SIG_IGN;
    stage="signal setup";
    if (sigaction(SIGPIPE,&sa,&oldpipe)==-1) { rc=errno; goto done; }
    pipe_action=1;
    if (scenario==2) {
        /* Block before ipc_open creates its logger: only the calling thread
         * will be unblocked, so SIGUSR1 cannot hit a log-writer instead. */
        sigemptyset(&usr); sigaddset(&usr,SIGUSR1);
        rc=pthread_sigmask(SIG_BLOCK,&usr,&oldmask);
        if (rc) goto done;
        mask_saved=1;
        sa.sa_handler=t15_signal; sa.sa_flags=0;
        if (sigaction(SIGUSR1,&sa,&oldusr)==-1) { rc=errno; goto done; }
        usr_action=1; t15_signal_seen=0;
    }
    stage="spawn";
    if (pipe(ctl)==-1 || pipe(data)==-1) { rc=errno; goto done; }
    (void)fcntl(ctl[0],F_SETFD,FD_CLOEXEC); (void)fcntl(ctl[1],F_SETFD,FD_CLOEXEC);
    (void)fcntl(data[0],F_SETFD,FD_CLOEXEC); (void)fcntl(data[1],F_SETFD,FD_CLOEXEC);
    rc=posix_spawn_file_actions_init(&actions);
    if (rc) goto done;
    actions_ready=1;
    rc=posix_spawn_file_actions_adddup2(&actions,ctl[0],STDIN_FILENO);
    if (!rc) rc=posix_spawn_file_actions_adddup2(&actions,data[1],STDOUT_FILENO);
    if (!rc) rc=posix_spawn_file_actions_addclose(&actions,ctl[0]);
    if (!rc) rc=posix_spawn_file_actions_addclose(&actions,ctl[1]);
    if (!rc) rc=posix_spawn_file_actions_addclose(&actions,data[0]);
    if (!rc) rc=posix_spawn_file_actions_addclose(&actions,data[1]);
    if (!rc) rc=posix_spawn(&pid,exe,&actions,NULL,peer_args,environ);
    if (rc) goto done;
    close(ctl[0]); ctl[0]=-1; close(data[1]); data[1]=-1;
    stage="peer readiness";
    rc=read_record(data[0],T15_READY,&record);
    if (rc) goto done;
    stage="open production client";
    rc=ipc_open_timeout_peer(&client,&cfg,name);
    if (rc) goto done;
    if (scenario==0) {
        stage="receive gate";
        rc=command(ctl[1],'H');
        if (!rc) rc=read_record(data[0],T15_HOLDING,&record);
        if (rc) goto done;
    }
    memset(reply,0xa5,sizeof reply);
    if (scenario==2) { rc=pthread_sigmask(SIG_UNBLOCK,&usr,NULL); if(rc) goto done; }
    stage="timed request";
    start=mono_now_ns();
    call_rc=ipc_request(client,IRR_MSG_PING,NULL,0,reply,sizeof reply,&n,timeout);
    elapsed=mono_now_ns()-start;
    if (scenario==2) (void)pthread_sigmask(SIG_BLOCK,&usr,NULL);
    if (call_rc!=(scenario==2 ? EINTR : ETIMEDOUT) || n!=0 ||
        elapsed>timeout+100*IRR_NS_PER_MS || (scenario!=2 && elapsed<timeout/2)) rc=EPROTO;
    for(size_t i=0;i<sizeof reply;i++) if(reply[i]!=0xa5) rc=EPROTO;
    if (scenario==2 && !t15_signal_seen) rc=EPROTO;
    if (rc) goto done;
    stage="cancellation evidence";
    if (scenario==0) {
        rc=command(ctl[1],'R');
        if (!rc) rc=read_record(data[0],T15_RESUMED,&record);
    } else {
        rc=read_record(data[0],T15_CANCELLED,&cancelled);
        if (!rc && (cancelled.cancelled!=1 || !cancelled.pending_rcvid ||
             (cancelled.stale_rc!=ESRCH && cancelled.stale_rc!=EAGAIN) ||
             cancelled.late_ret!=-1 || cancelled.late_errno!=ESRCH)) rc=EPROTO;
    }
    if (rc) goto done;
    stage="authenticated follow-up";
    next_rc=ipc_request(client,IRR_MSG_PING,NULL,0,reply,sizeof reply,&next_n,timeout);
    if (next_rc || next_n) { rc=EPROTO; goto done; }
    ipc_close(client); client=NULL;
    stage="peer cleanup";
    rc=command(ctl[1],'Q');
    if (!rc) rc=read_record(data[0],T15_FINAL,&final);
    if (!rc && (final.received!=(scenario==0 ? 1 : 2) ||
                 final.cancelled!=(scenario==0 ? 0 : 1))) rc=EPROTO;
done:
    if (client) ipc_close(client);
    if (pid>0) {
        if (ctl[1]>=0 && rc) (void)command(ctl[1],'Q');
        child_status=reap(pid,&forced);
        if (!rc && child_status) rc=child_status;
    }
    if (actions_ready) posix_spawn_file_actions_destroy(&actions);
    for(int i=0;i<2;i++) { if(ctl[i]>=0) close(ctl[i]); if(data[i]>=0) close(data[i]); }
    if (usr_action) (void)sigaction(SIGUSR1,&oldusr,NULL);
    if (mask_saved) (void)pthread_sigmask(SIG_SETMASK,&oldmask,NULL);
    if (pipe_action) (void)sigaction(SIGPIPE,&oldpipe,NULL);
    if (!rc) {
        uint64_t to=30*IRR_NS_PER_MS;
        int stale, saved;
        (void)TimerTimeout(CLOCK_MONOTONIC,_NTO_TIMEOUT_SEND|_NTO_TIMEOUT_REPLY,NULL,&to,NULL);
        stale=name_open(name,0); saved=errno;
        (void)TimerTimeout(CLOCK_MONOTONIC,0,NULL,NULL,NULL);
        if (stale!=-1) { name_close(stale); rc=EEXIST; }
        else if (saved!=ENOENT) rc=saved;
    }
    {
        FILE *file=fopen("results/t15-cases.csv","a+");
        if (!file) { if(!rc) rc=errno; }
        else {
            fseek(file,0,SEEK_END);
            if (!ftell(file)) fputs("case,timeout_ns,elapsed_ns,client_rc,reply_len,followup_rc,received,cancelled,stale_rc,late_ret,late_errno,rcvid,child_status,forced_kill,result\n",file);
            fprintf(file,"%s,%llu,%llu,%d,%u,%d,%d,%d,%d,%d,%d,%llu,%d,%d,%s\n",label,
                (unsigned long long)timeout,(unsigned long long)elapsed,call_rc,(unsigned)n,next_rc,
                final.received,final.cancelled,cancelled.stale_rc,cancelled.late_ret,cancelled.late_errno,
                (unsigned long long)cancelled.pending_rcvid,child_status,forced,rc ? "FAIL":"PASS");
            if (fclose(file)!=0 && !rc) rc=EIO;
        }
    }
    snprintf(out,cap,"%s rc=%d elapsed_us=%llu timeout_us=%llu followup=%d cancel=%d stale=%d late=%d/%d child=%d forced=%d stage=%s result=%d",
        label,call_rc,(unsigned long long)(elapsed/1000),(unsigned long long)(timeout/1000),next_rc,
        final.cancelled,cancelled.stale_rc,cancelled.late_ret,cancelled.late_errno,child_status,forced,stage,rc);
    return rc ? QT_FAIL : QT_PASS;
}

qt_verdict_t p3_timeout_send(char *out,size_t cap) { return timeout_case(0,out,cap); }
qt_verdict_t p3_timeout_reply(char *out,size_t cap) { return timeout_case(1,out,cap); }
qt_verdict_t p3_timeout_signal(char *out,size_t cap) { return timeout_case(2,out,cap); }
#endif

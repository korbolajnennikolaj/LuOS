// SPDX-License-Identifier: MIT
// Host-only harness. The actual LuOS MicroPython firmware is linked against
// Linux libc, with the minimal process and stat transport supplied here.
// This tests Python semantics, not the LuOS kernel or native doorbell.
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <rmi/process.h>
#include <rmi/stream.h>
#include <math.h>
#include "rmi.h"
#include "mp_luos.h"

uint64_t monotonic_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec; }
uint64_t realtime_ns(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec; }
uint64_t uptime_ms(void) { return monotonic_ns() / 1000000; }
int sleep_ms(uint64_t ms) { struct timespec t = { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000 }; return nanosleep(&t, NULL); }

// The target libc's calendar struct contains only the nine ISO C fields.
struct luos_tm { int sec, min, hour, mday, mon, year, wday, yday, isdst; };
struct luos_tm *host_gmtime_r(const time_t *s, struct luos_tm *out) {
    struct tm tm;
    if (!gmtime_r(s, &tm)) return NULL;
    *out = (struct luos_tm){tm.tm_sec,tm.tm_min,tm.tm_hour,tm.tm_mday,tm.tm_mon,tm.tm_year,tm.tm_wday,tm.tm_yday,tm.tm_isdst};
    return out;
}
time_t host_mktime(struct luos_tm *in) {
    struct tm tm = {.tm_sec=in->sec,.tm_min=in->min,.tm_hour=in->hour,.tm_mday=in->mday,.tm_mon=in->mon,.tm_year=in->year,.tm_isdst=in->isdst};
    time_t s = timegm(&tm);
    in->wday = tm.tm_wday;
    in->yday = tm.tm_yday;
    return s;
}
int host_isfinite(double x) { return isfinite(x); }
int host_isinf(double x) { return isinf(x); }
int host_isnan(double x) { return isnan(x); }
int host_signbit(double x) { return signbit(x); }

static char self_path[4096];
static struct { int pid, fd; } pipes[16];
int rmi_process_self(void) { return getpid(); }
int rmi_process_info(int pid, struct rmi_process_info *out) {
    if (pid != getpid()) { errno=EACCES; return -1; }
    memset(out,0,sizeof(*out)); out->pid=pid; out->ppid=getppid(); return 0;
}
int rmi_stream_create(int pid) { (void)pid; const char *s=getenv("LUOS_HOST_PIPE_FD"); return s ? atoi(s) : RMI_ERR_NOENT; }
int rmi_stream_accept(int pid,int offer) { (void)offer; for (int i=0;i<16;++i) if(pipes[i].pid==pid) { int fd=pipes[i].fd;pipes[i].pid=0;return fd; } return RMI_ERR_AGAIN; }
int rmi_stream_read(int fd,void *buf,uint32_t len) { int r=read(fd,buf,len); return r>=0?r:errno==EAGAIN?RMI_ERR_AGAIN:RMI_ERR_CLOSED; }
int rmi_stream_write(int fd,const void *buf,uint32_t len) { int r=write(fd,buf,len); return r>=0?r:errno==EAGAIN?RMI_ERR_AGAIN:RMI_ERR_CLOSED; }
int rmi_stream_release(int fd) { return close(fd); }
int rmi_stream_abort(int fd) { return close(fd); }
int rmi_stream_finish(int fd) { return close(fd); }

int rmi_process_spawn_options(const char *path, char *const argv[], char *const envp[], const char *cwd) {
    (void)envp;
    if (strcmp(path, "/rmi-script-servant") || !argv || strcmp(argv[0], "--python-worker")) { errno = EINVAL; return -1; }
    char *args[66];
    args[0] = self_path;
    size_t i = 0;
    while (argv[i]) { if (i >= 63) { errno = E2BIG; return -1; } args[i + 1] = argv[i]; ++i; }
    args[i + 1] = NULL;
    int fds[2] = {-1,-1};
    int slot = -1;
    for (size_t j=3;j<i;++j) if (argv[j][0]=='p') {
        for (int k=0;k<16;++k) if (!pipes[k].pid) { slot=k;break; }
        if (slot<0 || pipe2(fds,O_NONBLOCK)) return -1;
        if (fcntl(fds[0],F_SETFD,FD_CLOEXEC)<0) { close(fds[0]); close(fds[1]); return -1; }
        break;
    }
    pid_t pid = fork();
    if (pid == 0) {
        if (slot>=0) { close(fds[0]); char fd[32]; snprintf(fd,sizeof(fd),"%d",fds[1]); setenv("LUOS_HOST_PIPE_FD",fd,1); }

        if (cwd && chdir(cwd)) _exit(126);
        execv(self_path, args);
        _exit(127);
    }
    if (slot>=0) { close(fds[1]); if (pid>0) { pipes[slot].pid=pid;pipes[slot].fd=fds[0]; } else close(fds[0]); }
    return pid;
}
static int host_wait(int pid, int *out, int opts) {
    int status;
    int r = waitpid(pid, &status, opts);
    if (r > 0) *out = WIFSIGNALED(status) ? (0x10000 | WTERMSIG(status)) : WEXITSTATUS(status);
    return r;
}
int rmi_process_wait(int pid, int *status) { return host_wait(pid, status, 0); }
int rmi_process_try_wait(int pid, int *status) { int r = host_wait(pid, status, WNOHANG); return r > 0 ? 1 : r; }
int rmi_process_kill(int pid) { return kill(pid, SIGKILL); }

rmi_space_t rmi_import(rmi_space_kind_t kind, const char *path) { (void)kind; return strcmp(path, "fs") == 0 ? 1 : 0; }
int rmi_call(rmi_space_t sp,const char *fn,const rmi_value_t *args,int nargs,rmi_value_t *ret,int cap,int *nret) {
    if (sp != 1 || strcmp(fn,"stat") || nargs != 1 || cap != 1 || args[0].type != RMI_STR) return RMI_ERR_NOSYS;
    struct stat s;
    if (stat(args[0].u.s,&s)) return RMI_ERR_NOENT;
    char buf[128];
    snprintf(buf,sizeof(buf),"size=%lld mode=%o dir=%d",(long long)s.st_size,(unsigned)s.st_mode,S_ISDIR(s.st_mode));
    ret[0].type = RMI_STR;
    ret[0].u.s = strdup(buf);
    if (!ret[0].u.s) return RMI_ERR_NOMEM;
    *nret = 1;
    return RMI_OK;
}
void rmi_value_clear(rmi_value_t *v) { memset(v,0,sizeof(*v)); }
void rmi_value_free(rmi_value_t *v) { if(v->type == RMI_STR) free((void *)v->u.s); }
int rmi_value_set_str(rmi_value_t *v,const char *s) { v->type=RMI_STR; v->u.s=strdup(s); return v->u.s?RMI_OK:RMI_ERR_NOMEM; }
int rmi_value_set_bytes(rmi_value_t *v,const void *data,uint32_t len) { (void)v;(void)data;(void)len;return RMI_ERR_NOSYS; }
int rmi_value_type_from_name(const char *n) { (void)n;return RMI_ERR_NOSYS; }
int rmi_errno(void) { return RMI_ERR_NOSYS; }
const char *rmi_strerror(int err) { (void)err;return "unsupported host transport"; }
const char *rmi_version(void) { return "host test"; }
int rmi_get(rmi_space_t sp,const char *n,rmi_value_t *v) { (void)sp;(void)n;(void)v;return RMI_ERR_NOSYS; }
int rmi_set(rmi_space_t sp,const char *n,const rmi_value_t *v) { (void)sp;(void)n;(void)v;return RMI_ERR_NOSYS; }
int rmi_var(rmi_space_t sp,const char *n,rmi_type_t t,const rmi_value_t *v,int a) { (void)sp;(void)n;(void)t;(void)v;(void)a;return RMI_ERR_NOSYS; }
int rmi_list(rmi_space_kind_t k,rmi_space_t *o,int m) { (void)k;(void)o;(void)m;return RMI_ERR_NOSYS; }
int rmi_poll(uint32_t t) { (void)t;return RMI_ERR_NOSYS; }
int rmi_subscribe(rmi_space_t sp,const char *e,rmi_event_fn_t cb,void *ctx) { (void)sp;(void)e;(void)cb;(void)ctx;return RMI_ERR_NOSYS; }
int rmi_unsubscribe(rmi_space_t sp,const char *e,int id) { (void)sp;(void)e;(void)id;return RMI_ERR_NOSYS; }
int rmi_publish(rmi_space_t sp,const char *e,const rmi_value_t *a,int n) { (void)sp;(void)e;(void)a;(void)n;return RMI_ERR_NOSYS; }
rmi_space_t script_self_space;
int script_export_add(rmi_space_t sp,const char *n,int ref) { (void)sp;(void)n;(void)ref;return RMI_ERR_NOSYS; }
int script_export_find(rmi_space_t sp,const char *n) { (void)sp;(void)n;return -1; }
void script_export_remove(rmi_space_t sp,const char *n) { (void)sp;(void)n; }
void script_export_clear_all(void) {}
void script_track_space(rmi_space_t sp) { (void)sp; }

int main(int argc, char **argv) {
    signal(SIGPIPE,SIG_IGN);
    ssize_t n = readlink("/proc/self/exe",self_path,sizeof(self_path)-1);
    if (n < 0 || (size_t)n == sizeof(self_path)-1 || argc < 2) return 2;
    self_path[n] = 0;
    if (!strcmp(argv[1],"--python-worker")) return mp_luos_worker(argc-2,argv+2);
    FILE *f = fopen(argv[1],"rb");
    if (!f) return 2;
    if (fseek(f,0,SEEK_END)) return 2;
    long size = ftell(f);
    if (size < 0 || size > 1024*1024 || fseek(f,0,SEEK_SET)) return 2;
    char *src = malloc(size+1);
    if (!src || fread(src,1,size,f)!=(size_t)size) return 2;
    fclose(f);src[size]=0;
    if (mp_luos_init()) return 2;
    int result=mp_luos_exec_str(src);
    mp_luos_deinit();free(src);
    return result ? 1 : 0;
}

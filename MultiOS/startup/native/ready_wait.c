/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define _GNU_SOURCE
#include "ready_wait.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int64_t milliseconds(void) {
    struct timespec now;
    return clock_gettime(CLOCK_MONOTONIC,&now) ? -1 : (int64_t)now.tv_sec*1000+now.tv_nsec/1000000;
}

/* 1=exact ready, 0=empty/zero property, -1=reader failure, -2=query deadline. */
static int property_once(const struct multios_ready_options *o,int64_t deadline) {
    int fd[2];
    if (pipe2(fd,O_CLOEXEC|O_NONBLOCK)) return -1;
    pid_t child=fork();
    if (child<0) { close(fd[0]);close(fd[1]);return -1; }
    if (!child) {
        close(fd[0]);
        if (fcntl(fd[1],F_SETFL,0) || dup2(fd[1],1)<0 || dup2(o->error_fd,2)<0) _exit(126);
        close(fd[1]);execve(o->program,o->argv,o->env);_exit(127);
    }
    close(fd[1]);
    int64_t start=milliseconds(),until=start+o->query_timeout_ms;
    if (deadline<until) until=deadline;
    char buf[8];size_t used=0;int status=0,reaped=0,eof=0,rc=-1;
    while (start>=0) {
        int64_t now=milliseconds();
        if (now<0) break;
        if (now>=until) { rc=-2;break; }
        ssize_t n=read(fd[0],buf+used,sizeof(buf)-used);
        if (n>0) { used+=(size_t)n;if (used==sizeof(buf)) break; }
        else if (!n) eof=1;
        else if (errno!=EAGAIN && errno!=EINTR) break;
        if (!reaped) {
            pid_t got=waitpid(child,&status,WNOHANG);
            if (got==child) reaped=1;
            else if (got<0 && errno!=EINTR) break;
        }
        if (reaped && eof) {
            /* read/waitpid can be followed by a scheduler pause. A completed
             * reader must still be inside this query's deadline at acceptance. */
            now=milliseconds();
            if (now<0) break;
            if (now>=until) { rc=-2;break; }
            if (WIFEXITED(status) && !WEXITSTATUS(status)) {
                if (used==2 && !memcmp(buf,"1\n",2)) rc=1;
                else if ((used==1 && buf[0]=='\n') || (used==2 && !memcmp(buf,"0\n",2))) rc=0;
            }
            break;
        }
        now=milliseconds();
        if (now<0) break;
        if (now>=until) { rc=-2;break; }
        struct pollfd pollfd={.fd=fd[0],.events=POLLIN};
        int pause=(int)(until-now);if (pause>10) pause=10;
        if (poll(&pollfd,1,pause)<0 && errno!=EINTR) break;
        if (eof) usleep(1000);
    }
    close(fd[0]);
    if (!reaped) {
        /* Own direct child only; never signal a caller or a guessed PID. */
        kill(child,SIGKILL);
        while (waitpid(child,&status,0)<0 && errno==EINTR) {}
    }
    return rc;
}

int multios_ready_wait(const struct multios_ready_options *o,unsigned *elapsed) {
    if (elapsed) *elapsed=0;
    if (!o || !elapsed || !o->program || o->program[0]!='/' || !o->argv || !o->argv[0] ||
        !o->env || o->error_fd<0 || !o->timeout_ms || o->timeout_ms>60000 ||
        !o->query_timeout_ms || o->query_timeout_ms>o->timeout_ms) return MULTIOS_READY_SYSTEM_ERROR;
    int64_t begin=milliseconds();
    if (begin<0) return MULTIOS_READY_SYSTEM_ERROR;
    int result=MULTIOS_READY_TIMEOUT;
    for (;;) {
        int64_t now=milliseconds();
        if (now<0) { result=MULTIOS_READY_SYSTEM_ERROR;break; }
        if (now>=begin+o->timeout_ms) break;
        int value=property_once(o,begin+o->timeout_ms);
        now=milliseconds();
        if (now<0) { result=MULTIOS_READY_SYSTEM_ERROR;break; }
        if (now>=begin+o->timeout_ms) break;
        if (value==1) { result=MULTIOS_READY;break; }
        if (value<0) { result=MULTIOS_READY_READER_ERROR;break; }
        int64_t remaining=begin+o->timeout_ms-now;
        usleep((useconds_t)(remaining<20 ? remaining*1000 : 20000));
    }
    int64_t end=milliseconds();
    if (end<begin) return MULTIOS_READY_SYSTEM_ERROR;
    *elapsed=(unsigned)(end-begin);
    if (result==MULTIOS_READY && end>=begin+o->timeout_ms) result=MULTIOS_READY_TIMEOUT;
    return result;
}

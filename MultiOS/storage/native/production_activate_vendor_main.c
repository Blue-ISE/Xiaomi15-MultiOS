/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Normal Android variant of the same caller. No runtime path override. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#define MULTIOS_PRODUCTION_VENDOR 1
#define main multios_shared_production_main
#include "production_activate_main.c"
#undef main
#include "effective_fstab.h"
#include "../../startup/native/ready_notify.h"

/* init normally sends service stderr to /dev/null. Keep the existing error
 * messages in the kernel log that the device's oops recorder already saves.
 * This is diagnostic only: failure must not change any admission decision. */
static void vendor_persistent_stderr(void) {
#ifdef __ANDROID__
    int fd=open("/dev/kmsg",O_WRONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    struct stat st;
    if (fd<0) return;
    if (!fstat(fd,&st) && S_ISCHR(st.st_mode) && major(st.st_rdev)==1 && minor(st.st_rdev)==11) {
        if (fd!=STDERR_FILENO) (void)dup2(fd,STDERR_FILENO);
        else (void)fcntl(fd,F_SETFD,0);
    }
    if (fd!=STDERR_FILENO) close(fd);
#endif
}

static int vendor_complete(void *context,const struct multios_disk_report *report,
    const struct multios_existing_result *result,char *why,size_t n) {
    return multios_effective_fstab_recheck(context,why,n) ||
        multios_production_holders(report,result,why,n) || multios_ready_notify(why,n);
}

int main(int argc,char **argv) {
    /* Preserve the shared caller's usage/root diagnostics without storage work. */
    if (argc!=1 || getuid() || geteuid()) return multios_shared_production_main(argc,argv);
    vendor_persistent_stderr();
    struct multios_effective_fstab *guard=NULL;
    struct multios_effective_fstab_report observed;char why[512];
    if (multios_effective_fstab_open(&guard,&observed,why,sizeof(why))) {
        fprintf(stderr,"%s; startup_ready=0\n",why);return 1;
    }
    fprintf(stderr,"effective_fstab sha256=%s bytes=%llu mount_id=%llu namespace=%llu:%llu "
        "mount=%s root=%s source=%s fs=%s startup_ready=0\n",observed.sha256,
        (unsigned long long)observed.bytes,(unsigned long long)observed.mount_id,
        (unsigned long long)observed.namespace_dev,(unsigned long long)observed.namespace_ino,
        observed.mountpoint,observed.mount_root,observed.mount_source,observed.filesystem);
    int rc=multios_production_run(argc,argv,vendor_complete,guard);
    multios_effective_fstab_close(guard);return rc;
}

/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Compose existing components under one live maintenance export context. */
#include "backup_export.h"
#include "backup_worker.h"
#include <stdio.h>
#include <string.h>
static int fail(char *why,size_t n,const char *text) {
    if (why && n) snprintf(why,n,"%s",text);
    return -1;
}
int multios_backup_publish_cold(int profile,int disk,int metadata,int backup,int tool,int staging,
    const struct multios_backup_worker_spec *borrowed,uint32_t deadline,char *why,size_t n) {
    if (!borrowed || !why || !n || deadline<1000 || deadline>120000)
        return fail(why,n,"fixed authenticated Backup publication context/deadline required");
    struct multios_production_profile p;
    if (multios_production_profile_read(profile,&p,why,n)) return -1;
    struct multios_backup_export out={.metadata_fd=-1,.maintenance_fd=-1};
    int rc=-1;
    if (multios_backup_export_begin(disk,metadata,tool,&p,staging,&out,why,n)) goto done;
    struct multios_backup_worker_spec worker=*borrowed;
    worker.profile_fd=profile;worker.metadata_fd=out.metadata_fd;worker.tool_fd=tool;worker.maintenance_fd=out.maintenance_fd;
    if (multios_backup_worker_run(backup,&p,&out.disk,&worker,deadline,why,n)) goto done;
    struct multios_disk_report before,after;struct multios_production_cold physical,copy;
    if (multios_disk_read_stable(disk,&p.disk,&before,why,n) || memcmp(&before,&out.disk,sizeof(before))) {
        fail(why,n,"post-publication complete UFS audit differs; preserve all publication evidence");goto done;
    }
    if (multios_production_cold_check(tool,metadata,&p,&physical,why,n) || memcmp(&physical,&out.cold,sizeof(physical))) {
        fail(why,n,"post-publication physical cold metadata differs; preserve all publication evidence");goto done;
    }
    if (multios_production_cold_check(tool,out.metadata_fd,&p,&copy,why,n) || memcmp(&copy,&out.cold,sizeof(copy))) {
        fail(why,n,"post-publication immutable export differs; preserve all publication evidence");goto done;
    }
    if (multios_disk_read_stable(disk,&p.disk,&after,why,n) || memcmp(&after,&out.disk,sizeof(after))) {
        fail(why,n,"post-cold complete UFS audit differs; preserve all publication evidence");goto done;
    }
    snprintf(why,n,"Backup published and ordinarily unmounted; full cold state rechecked under maintenance; no activation/restore grant");rc=0;
done:
    multios_backup_export_close(&out);return rc;
}

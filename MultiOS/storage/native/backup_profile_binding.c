/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "backup_profile_binding.h"
#include "production_activation.h"
#include <stdio.h>
#include <string.h>

static int fail(char *out,size_t bytes,char *why,size_t n,const char *message) {
    if (out && bytes) out[0]=0;
    if (why && n) snprintf(why,n,"%s",message);
    return -1;
}
static void guid(const unsigned char *in,char out[37]) {
    static const unsigned order[]={3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    static const char hex[]="0123456789abcdef";unsigned used=0;
    for (unsigned i=0;i<16;i++) {
        if (i==4 || i==6 || i==8 || i==10) out[used++]='-';
        out[used++]=hex[in[order[i]]>>4];out[used++]=hex[in[order[i]]&15];
    }
    out[used]=0;
}
int multios_backup_profile_binding_fd(int fd,char *out,size_t bytes,char *why,size_t n) {
    if (!out || !bytes || !why || !n) return fail(out,bytes,why,n,"bounded profile binding output required");
    out[0]=0;struct multios_production_profile p;
    if (multios_production_profile_read(fd,&p,why,n)) return -1;
    char disk[37],roles[3][37],wwid[511];size_t used=0;
    guid(p.disk.gpt.disk_guid,disk);
    for (unsigned i=0;i<3;i++) guid(p.disk.gpt.roles[i].unique_guid,roles[i]);
    for (size_t i=0;p.disk.identity.wwid[i];i++) {
        unsigned char c=(unsigned char)p.disk.identity.wwid[i];
        if (c=='"' || c=='\\') wwid[used++]='\\';
        wwid[used++]=(char)c;
    }
    wwid[used]=0;
    int count=snprintf(out,bytes,
        "{\"deployment\":{\"schema\":1,\"pool_uuid\":\"%s\",\"profile_sha256\":\"%s\","
        "\"disk\":{\"wwid\":\"%s\",\"lun\":%llu,\"bytes\":%llu,\"logical_bytes\":%u,\"guid\":\"%s\"},"
        "\"roles\":{\"metadata\":{\"guid\":\"%s\",\"start512\":%llu,\"sectors512\":%llu},"
        "\"data\":{\"guid\":\"%s\",\"start512\":%llu,\"sectors512\":%llu},"
        "\"backup\":{\"guid\":\"%s\",\"start512\":%llu,\"sectors512\":%llu}}},\"tool_sha256\":\"%s\"}",
        p.transaction.config_id,p.transaction.profile_sha256,wwid,
        (unsigned long long)p.disk.identity.lun,(unsigned long long)p.disk.identity.bytes,p.disk.identity.logical,disk,
        roles[0],(unsigned long long)p.disk.gpt.roles[0].start512,(unsigned long long)p.disk.gpt.roles[0].sectors512,
        roles[1],(unsigned long long)p.disk.gpt.roles[1].start512,(unsigned long long)p.disk.gpt.roles[1].sectors512,
        roles[2],(unsigned long long)p.disk.gpt.roles[2].start512,(unsigned long long)p.disk.gpt.roles[2].sectors512,p.tool_sha256);
    if (count<0 || (size_t)count>=bytes) return fail(out,bytes,why,n,"complete profile binding output exceeds buffer");
    snprintf(why,n,"original trusted profile serialized; physical provenance/current state remain caller obligations");return 0;
}

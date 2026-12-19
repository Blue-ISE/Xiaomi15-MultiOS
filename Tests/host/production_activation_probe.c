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
#include "production_activation.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
int main(int argc,char **argv) {
    if (argc<3) return 2;
    if (!strcmp(argv[1],"lock") || !strcmp(argv[1],"publish")) {
        char why[512];int parent=open(argv[2],O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);if (parent<0) return 2;
        if (!strcmp(argv[1],"publish")) {
            int rc=multios_production_publish_at(parent,(uint64_t)makedev(253,42),why,sizeof(why));close(parent);
            if (rc) fprintf(stderr,"%s\n",why);
            return rc ? 1 : 0;
        }
        int first=multios_production_maintenance_at(parent,why,sizeof(why));
        if (first<0) { fprintf(stderr,"%s\n",why);close(parent);return 1; }
        int second=multios_production_maintenance_at(parent,why,sizeof(why));
        if (second>=0) { close(second);close(first);close(parent);return 1; }
        close(first);second=multios_production_maintenance_at(parent,why,sizeof(why));
        close(parent);if (second<0) return 1;close(second);return 0;
    }
    int fd=open(argv[2],O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if (fd<0) return 2;
    struct multios_production_profile p;char why[512];int rc;
    if (!strcmp(argv[1],"trusted")) rc=multios_production_profile_read(fd,&p,why,sizeof(why));
    else {
        char body[32768];ssize_t count=read(fd,body,sizeof(body));
        rc=count<0 ? -1 : multios_production_profile_parse(body,(size_t)count,&p,why,sizeof(why));
    }
    close(fd);
    if (rc) { fprintf(stderr,"%s\n",why);return 1; }
    if (!strcmp(argv[1],"cold") || !strcmp(argv[1],"cold-history")) {
        if (argc!=5) return 2;
        int tool=open(argv[3],O_RDONLY|O_CLOEXEC),metadata=open(argv[4],O_RDONLY|O_CLOEXEC);
        struct multios_production_cold result;
        rc=multios_production_cold_check(tool,metadata,&p,&result,why,sizeof(why));close(tool);close(metadata);
        if (rc) { fprintf(stderr,"%s\n",why);return 1; }
        printf("%llu %llu %llu",(unsigned long long)result.transaction,
            (unsigned long long)result.mapped_blocks,(unsigned long long)result.mapping_records);
        if (!strcmp(argv[1],"cold-history")) printf(" %llu",(unsigned long long)result.time);
        putchar('\n');
    } else printf("%llu %llu %llu %u %u\n",(unsigned long long)p.thin.metadata_bytes,
        (unsigned long long)p.thin.data_bytes,(unsigned long long)p.thin.sectors_a,
        (unsigned)p.disk.identity.dev,(unsigned)p.thin.id_b);
    return 0;
}

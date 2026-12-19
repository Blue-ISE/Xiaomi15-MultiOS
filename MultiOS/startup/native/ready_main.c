/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Fixed read-only vendor entry for the existing bounded P19 reader. A ready
 * observation only confirms this property; its sole trusted writer, mapping,
 * capacity, policy and FBE gates remain separate deployment requirements. */
#define _GNU_SOURCE
#include "ready_wait.h"
#include "../../storage/native/production_slot.h"
#include <stdio.h>

int main(int argc,char **argv) {
    (void)argv;
    if (argc!=1) { fputs("usage: " MULTIOS_PRODUCTION_READY_COMMAND " (fixed property reader only)\n",stderr);return 2; }
    char *const args[]={"getprop",MULTIOS_PRODUCTION_READY_PROPERTY,NULL};
    char *const environment[]={"PATH=/system/bin:/vendor/bin","LANG=C",NULL};
    const struct multios_ready_options options={
        .program="/system/bin/getprop",.argv=args,.env=environment,
        .timeout_ms=3000,.query_timeout_ms=500,.error_fd=2,
    };
    unsigned elapsed=0;
    int result=multios_ready_wait(&options,&elapsed);
    if (result!=MULTIOS_READY) {
        fprintf(stderr,"fixed vendor ready observation failed result=%d elapsed_ms=%u\n",result,elapsed);
        return 1;
    }
    printf("ready_observed=1 elapsed_ms=%u\n",elapsed);return 0;
}

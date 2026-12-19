/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Host build-time adapter to the production grammar. Never installed on phone. */
#include "production_activation.h"
#include <stdio.h>
#include <string.h>

int main(void) {
    char body[16385],why[512];struct multios_production_profile profile;
    size_t count=fread(body,1,sizeof(body),stdin);
    if (ferror(stdin) || count==sizeof(body)) { fputs("profile input exceeds bound\n",stderr);return 2; }
    if (multios_production_profile_parse(body,count,&profile,why,sizeof(why))) {
        fprintf(stderr,"%s\n",why);return 1;
    }
    printf("%s\n",profile.transaction.profile_sha256);return 0;
}

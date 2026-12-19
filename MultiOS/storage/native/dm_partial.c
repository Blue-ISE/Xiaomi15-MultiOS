/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "dm_partial.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

const char *multios_dm_stage_name(enum multios_dm_stage s) {
    static const char *names[]={"invalid-preserved","absent","matched-empty","matched-inactive","matched-active",
        "matched-suspended","matched-updating","busy-preserved","foreign-preserved","unstable-preserved"};
    return (unsigned)s<sizeof(names)/sizeof(names[0]) ? names[s] : names[0];
}
static int bounded(const char *s,size_t n,int empty) {
    if (!memchr(s,0,n) || (!empty && !*s)) return 0;
    for (;*s;s++) if ((unsigned char)*s<32 || (unsigned char)*s>126 || *s=='/') return 0;
    return 1;
}
static int valid(const struct multios_dm_view *v) {
    if (v->present>1 || v->active>1 || v->inactive>1 || v->suspended>1 || v->open_count>INT32_MAX ||
        !bounded(v->name,sizeof(v->name),!v->present) || !bounded(v->uuid,sizeof(v->uuid),!v->present)) return 0;
    if (!v->present) return !v->dev && !v->active && !v->inactive && !v->suspended && !v->targets &&
        !v->open_count && !v->event_nr && !v->name[0] && !v->uuid[0];
    return v->dev && ((!v->active && !v->targets) || (v->active && v->targets));
}
static int same(const struct multios_dm_view *a,const struct multios_dm_view *b) {
    return a->dev==b->dev && a->present==b->present && a->active==b->active && a->inactive==b->inactive &&
        a->suspended==b->suspended && a->targets==b->targets && a->open_count==b->open_count && a->event_nr==b->event_nr &&
        !strcmp(a->name,b->name) && !strcmp(a->uuid,b->uuid);
}
int multios_dm_partial(const struct multios_dm_view *a,const struct multios_dm_view *b,const struct multios_dm_expected *e,
    struct multios_dm_decision *out,char *why,size_t size) {
    if (out) *out=(struct multios_dm_decision){.stage=MULTIOS_DM_INVALID,.preserve=1};
    if (!a || !b || !e || !out || !why || !size || !bounded(e->name,sizeof(e->name),0) ||
        !bounded(e->uuid,sizeof(e->uuid),0) || !valid(a) || !valid(b)) {
        if (why && size) snprintf(why,size,"bounded coherent observations required");
        return -1;
    }
    enum multios_dm_stage stage;
    if (!same(a,b)) stage=MULTIOS_DM_UNSTABLE;
    else if (!a->present) stage=MULTIOS_DM_ABSENT;
    else if (strcmp(a->name,e->name) || strcmp(a->uuid,e->uuid)) stage=MULTIOS_DM_FOREIGN;
    else if (a->open_count) stage=MULTIOS_DM_BUSY;
    else if (!a->active && !a->inactive) stage=MULTIOS_DM_EMPTY;
    else if (!a->active) stage=MULTIOS_DM_INACTIVE;
    else if (a->inactive) stage=MULTIOS_DM_UPDATING;
    else if (a->suspended) stage=MULTIOS_DM_SUSPENDED;
    else stage=MULTIOS_DM_ACTIVE;
    *out=(struct multios_dm_decision){.stage=stage,.cleanup_candidate=stage==MULTIOS_DM_EMPTY,
        .preserve=stage!=MULTIOS_DM_EMPTY && stage!=MULTIOS_DM_ABSENT,.startup_ready=0};
    snprintf(why,size,"%s; observation grants no startup or deletion",multios_dm_stage_name(stage));return 0;
}

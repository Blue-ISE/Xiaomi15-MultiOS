/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* The kernel boundary alone is replaced. Journal and status parser are real. */
#define _GNU_SOURCE
#include "existing_activation.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/sysmacros.h>
#include <unistd.h>

struct object { int present,active,loaded; uint64_t dev; char name[128],uuid[129],params[256]; };
static struct object objects[2];
static const char *scenario;
static int bad_request,mutations,queries;
static unsigned fail_step;
static uint64_t metadata_dev,data_dev,pool_dev;
static uint64_t a_sectors=196608;
#define IS(s) (!strcmp(scenario,(s)))
#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"failed %s:%d %s errno=%d\n",scenario,__LINE__,#x,errno);return 1; } } while (0)

int __real_multios_txn_advance(struct multios_txn *,const struct multios_txn_event *,char *,size_t);
int __wrap_multios_txn_advance(struct multios_txn *txn,const struct multios_txn_event *event,char *why,size_t n) {
    if (event->step==fail_step) { errno=EIO;snprintf(why,n,"fixture journal failure");return -1; }
    return __real_multios_txn_advance(txn,event,why,n);
}

int __wrap_ioctl(int fd,unsigned long op,...) {
    va_list args;va_start(args,op);struct dm_ioctl *d=va_arg(args,struct dm_ioctl *);va_end(args);
    if (fd!=123 || d->version[0]!=4 || d->data_start!=sizeof(*d)) { bad_request=1;errno=EINVAL;return -1; }
    /* Linux __find_device_hash_cell rejects multiple lookup selectors. */
    if (op!=DM_DEV_CREATE && ((d->name[0] && (d->dev || d->uuid[0])) || (d->uuid[0] && d->dev))) {
        bad_request=1;errno=EINVAL;return -1;
    }
    unsigned side=!strcmp(d->name,"multios-data-a");struct object *o=&objects[side];
    if (strcmp(d->name,side ? "multios-data-a" : "multios_pool")) { bad_request=1;errno=EINVAL;return -1; }
    if (op==DM_DEV_STATUS) {
        queries++;
        if (IS("status-io")) { errno=EACCES;return -1; }
        if (!o->present) { errno=ENXIO;return -1; }
    } else if (op==DM_DEV_CREATE) {
        if (o->present) { errno=EEXIST;return -1; }
        mutations++;o->present=1;o->dev=side ? makedev(253,43) : pool_dev;
        strcpy(o->name,d->name);strcpy(o->uuid,d->uuid);
    } else if (op==DM_TABLE_LOAD) {
        mutations++;
        if ((side && IS("missing-id")) || (!side && IS("pool-load"))) { errno=ENODATA;return -1; }
        struct dm_target_spec *t=(void *)((unsigned char *)d+d->data_start);
        const char *p=(const char *)(t+1);char want[256];
        if (side) snprintf(want,sizeof(want),"%u:%u 1",major((dev_t)pool_dev),minor((dev_t)pool_dev));
        else snprintf(want,sizeof(want),"%u:%u %u:%u 128 8 1 no_discard_passdown",
            major((dev_t)metadata_dev),minor((dev_t)metadata_dev),major((dev_t)data_dev),minor((dev_t)data_dev));
        if (d->target_count!=1 || t->sector_start || t->length!=(side ? a_sectors : 196608) || strcmp(t->target_type,side ? "thin" : "thin-pool") || strcmp(p,want)) {
            bad_request=1;errno=EINVAL;return -1;
        }
        strcpy(o->params,p);o->loaded=1;
    } else if (op==DM_DEV_SUSPEND) {
        mutations++;
        if ((side && IS("a-resume")) || (!side && IS("pool-resume"))) { errno=EIO;return -1; }
        if (!o->loaded || (d->flags&DM_SUSPEND_FLAG)) { bad_request=1;errno=EINVAL;return -1; }
        o->active=1;
    } else if (op==DM_TABLE_STATUS) {
        queries++;
        int table=!!(d->flags&DM_STATUS_TABLE_FLAG);
        struct dm_target_spec *t=(void *)((unsigned char *)d+d->data_start);memset(t,0,sizeof(*t));
        t->length=IS("bad-table") ? 196607 : side ? a_sectors : 196608;strcpy(t->target_type,side ? "thin" : "thin-pool");
        char *p=(void *)(t+1);
        if (table) strcpy(p,o->params);
        else snprintf(p,1024,"0 %s/4096 %s/1536 - %s no_discard_passdown %s %s 8",
            IS("pool-metadata-full") ? "4096" : "1",
            (IS("pool-full") || IS("pool-full-equal") || IS("pool-full-dual")) ? "1536" : "1",
            IS("pool-readonly") ? "ro" : IS("pool-out-of-space") ? "out_of_data_space" : "rw",
            IS("pool-error-policy") ? "error_if_no_space" : "queue_if_no_space",IS("pool-needs-check") ? "needs_check" : "-");
        d->data_size=d->data_start+sizeof(*t)+(uint32_t)strlen(p)+1;
    } else { bad_request=1;errno=EINVAL;return -1; }
    d->dev=o->dev;strcpy(d->name,o->name);strcpy(d->uuid,o->uuid);
    d->target_count=o->loaded ? 1 : 0;d->flags=o->active ? DM_ACTIVE_PRESENT_FLAG : 0;
    if (!o->active && o->loaded) d->flags|=DM_INACTIVE_PRESENT_FLAG;
    if (op!=DM_TABLE_STATUS) d->data_size=offsetof(struct dm_ioctl,data); /* real header-only ABI */
    if (IS("bad-header") && op==DM_DEV_CREATE) d->data_size=1;
    if (IS("bad-uuid") && op==DM_TABLE_STATUS) strcpy(d->uuid,"other-object");
    if (IS("bad-device") && op==DM_TABLE_STATUS) d->dev=makedev(253,99);
    if (IS("bad-offset") && op==DM_TABLE_STATUS) d->data_start++;
    return 0;
}

int main(int argc,char **argv) {
    if (argc!=3) return 2;
    scenario=argv[1];metadata_dev=makedev(IS("dynamic-dev") ? 65 : 8,17);data_dev=makedev(IS("dynamic-dev") ? 65 : 8,18);pool_dev=makedev(253,42);
    struct multios_thin_profile profile={.metadata_bytes=16777216,.data_bytes=100663296,.chunk_sectors=128,.low_water_blocks=8,.id_a=1,.sectors_a=196608};
    /* Zero physical free space remains inadmissible outside the equal-size
     * single-A contract; do not turn this into an oversubscription change. */
    if (IS("pool-full")) profile.sectors_a+=128;
    if (IS("pool-full-dual")) { profile.id_b=2;profile.sectors_b=profile.sectors_a; }
    a_sectors=profile.sectors_a;
    struct multios_disk_expect expected={0};expected.identity=(struct multios_disk_identity){.bytes=268435456,.logical=4096,.provider=MULTIOS_DISK_UFS,.lun=5};strcpy(expected.identity.wwid,"ufs-unit-012345");
    expected.gpt.disk_bytes=268435456;expected.gpt.logical_bytes=4096;expected.gpt.disk_guid[0]=17;
    expected.gpt.roles[0]=(struct multios_gpt_partition){.start512=2048,.sectors512=32768};
    expected.gpt.roles[1]=(struct multios_gpt_partition){.start512=34816,.sectors512=196608};
    expected.gpt.roles[2]=(struct multios_gpt_partition){.start512=296960,.sectors512=16384};
    struct multios_disk_report report={.identity=expected.identity,.role_devs={metadata_dev,data_dev,makedev(8,19)},.partitions=3};
    report.identity.dev=makedev(8,16);memcpy(report.disk_guid,expected.gpt.disk_guid,16);
    int input_failure=0;
    if (!strncmp(scenario,"external-",9)) {
        expected.gpt.role_count=2;memset(&expected.gpt.roles[2],0,sizeof(expected.gpt.roles[2]));
        report.role_devs[2]=0;report.partitions=2;
        if (IS("external-extra-device")) { report.role_devs[2]=makedev(8,19);input_failure=1; }
        if (IS("external-partial-role")) { expected.gpt.roles[2].sectors512=8;input_failure=1; }
    }
    if (IS("wrong-wwid")) { strcpy(report.identity.wwid,"foreign-disk");input_failure=1; }
    if (IS("wrong-lun")) { report.identity.lun++;input_failure=1; }
    if (IS("wrong-guid")) { report.disk_guid[0]++;input_failure=1; }
    if (IS("wrong-provider")) { report.identity.provider=MULTIOS_DISK_RAM;input_failure=1; }
    if (IS("wrong-geometry")) { profile.data_bytes+=512;input_failure=1; }
    if (IS("same-role")) { report.role_devs[1]=report.role_devs[0];input_failure=1; }
    if (IS("unterminated-report")) { memset(report.identity.wwid,'x',sizeof(report.identity.wwid));input_failure=1; }
    if (IS("unterminated-expect")) { memset(expected.identity.wwid,'x',sizeof(expected.identity.wwid));input_failure=1; }
    if (IS("role-overlap")) { expected.gpt.roles[2].start512=40000;input_failure=1; }
    if (IS("zero-guid")) { memset(expected.gpt.disk_guid,0,16);memset(report.disk_guid,0,16);input_failure=1; }
    if (IS("zero-chunk")) { profile.chunk_sectors=0;input_failure=1; }
    if (IS("nonterminated-paths")) { memset(profile.metadata,'x',sizeof(profile.metadata));memset(profile.data,'x',sizeof(profile.data)); }
    if (IS("foreign-pool") || IS("foreign-a")) { unsigned i=IS("foreign-a");objects[i].present=1;objects[i].dev=makedev(253,91);strcpy(objects[i].name,i ? "multios-data-a" : "multios_pool");strcpy(objects[i].uuid,"foreign"); }
    struct multios_txn_expected e={.operation=MULTIOS_TXN_ACTIVATE_A};strcpy(e.config_id,"11111111-2222-4333-8444-555555555501");memset(e.profile_sha256,'a',64);
    int parent=open(argv[2],O_DIRECTORY|O_RDONLY|O_CLOEXEC);REQUIRE(parent>=0);
    char why[256];struct multios_txn *txn=NULL;REQUIRE(!multios_txn_acquire_fixture(parent,&e,&txn,why,sizeof(why)));
    if (IS("reopened")) { multios_txn_close(txn);REQUIRE(!multios_txn_acquire_fixture(parent,&e,&txn,why,sizeof(why)));input_failure=1; }
    if (IS("journal-create-pool")) fail_step=MULTIOS_TXN_POOL_CREATED;
    if (IS("journal-create-a")) fail_step=MULTIOS_TXN_A_CREATED;
    if (IS("journal-resume")) fail_step=MULTIOS_TXN_POOL_RESUMED;
    struct multios_existing_result result;
    if (IS("alias-profile") || IS("alias-report") || IS("alias-expect") || IS("alias-why")) {
        union { struct multios_thin_profile p;struct multios_disk_report r;struct multios_disk_expect e;struct multios_existing_result o; } alias;
        memset(&alias,0,sizeof(alias));int rc;
        if (IS("alias-profile")) { alias.p=profile;rc=multios_existing_activate(123,txn,&alias.p,&expected,&report,&alias.o,why,sizeof(why));REQUIRE(!memcmp(&alias.p,&profile,sizeof(profile))); }
        else if (IS("alias-report")) { alias.r=report;rc=multios_existing_activate(123,txn,&profile,&expected,&alias.r,&alias.o,why,sizeof(why));REQUIRE(!memcmp(&alias.r,&report,sizeof(report))); }
        else if (IS("alias-expect")) { alias.e=expected;rc=multios_existing_activate(123,txn,&profile,&alias.e,&report,&alias.o,why,sizeof(why));REQUIRE(!memcmp(&alias.e,&expected,sizeof(expected))); }
        else rc=multios_existing_activate(123,txn,&profile,&expected,&report,&result,(char *)&result,sizeof(result));
        REQUIRE(rc<0);REQUIRE(!mutations && !queries);multios_txn_close(txn);close(parent);puts("PASS");return 0;
    }
    int rc=multios_existing_activate(123,txn,&profile,&expected,&report,&result,why,sizeof(why));
    REQUIRE(!bad_request);REQUIRE(!result.startup_ready);
    struct multios_txn_status status;REQUIRE(!multios_txn_status(txn,&status,why,sizeof(why)));REQUIRE(!status.startup_ready);
    if (IS("success") || IS("dynamic-dev") || IS("nonterminated-paths") || IS("external-success") || IS("pool-full-equal")) {
        REQUIRE(!rc);REQUIRE(result.mappings_verified);REQUIRE(status.step==MULTIOS_TXN_VERIFIED);REQUIRE(status.ack_mask==3);
        REQUIRE(objects[0].active && objects[1].active);REQUIRE(result.objects[0].dev==pool_dev);REQUIRE(result.objects[1].dev==makedev(253,43));
    } else {
        REQUIRE(rc<0);REQUIRE(!result.mappings_verified);
        if (input_failure) REQUIRE(!mutations && !queries);
        if (IS("missing-id")) { REQUIRE(objects[0].active && objects[1].present && !objects[1].active);REQUIRE(status.step==MULTIOS_TXN_ABORT);REQUIRE(result.failure_errno==ENODATA); }
        if (IS("foreign-pool")) { REQUIRE(!mutations);REQUIRE(!strcmp(objects[0].uuid,"foreign")); }
        if (IS("foreign-a")) { REQUIRE(!mutations);REQUIRE(!strcmp(objects[1].uuid,"foreign")); }
        if (IS("journal-create-pool")) { REQUIRE(objects[0].present);REQUIRE(result.objects[0].dev==pool_dev);REQUIRE(!objects[1].present); }
        if (IS("journal-create-a")) { REQUIRE(objects[0].active && objects[1].present);REQUIRE(result.objects[1].dev==makedev(253,43)); }
        if (IS("journal-resume")) REQUIRE(objects[0].active && !objects[1].present);
        if (IS("status-io")) REQUIRE(!mutations);
        if (IS("pool-load")) { REQUIRE(objects[0].present && !objects[0].active && !objects[1].present);REQUIRE(status.step==MULTIOS_TXN_ABORT); }
        if (IS("pool-resume")) { REQUIRE(objects[0].loaded && !objects[0].active && !objects[1].present);REQUIRE(status.step==MULTIOS_TXN_ABORT); }
        if (IS("a-resume")) { REQUIRE(objects[0].active && objects[1].loaded && !objects[1].active);REQUIRE(status.step==MULTIOS_TXN_ABORT); }
        if (IS("bad-device") || IS("bad-table") || IS("bad-uuid") || IS("pool-full") || IS("pool-full-dual") || IS("pool-readonly") || IS("pool-needs-check") || IS("pool-error-policy") || IS("bad-offset") || IS("pool-metadata-full") || IS("pool-out-of-space")) REQUIRE(objects[0].active && !objects[1].present);
    }
    multios_txn_close(txn);close(parent);puts("PASS");return 0;
}

/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Native adapter for the existing thin_metadata_contract.py rules. Expat and
 * upstream thin_check/dump own XML and binary metadata parsing respectively.
 * Only existing single-A ordinary mappings are accepted; no repair options. */
#define _GNU_SOURCE
#include "production_activation.h"
#include "txn_hash.h"
#include <errno.h>
#include <expat.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* Strict upstream numeric fields fit within 256 bytes per logical chunk,
 * plus a 1MiB superblock/device envelope at the profile's complete budget. */
#define XML_BYTES_MAX (UINT64_C(512)*1024*1024)
#define RECORDS_MAX MULTIOS_PRODUCTION_MAPPING_RECORDS_MAX
#define TOOL_SECONDS 120
struct extent { uint64_t begin,end; };
struct xml_state {
    XML_Parser parser;const struct multios_production_profile *profile;
    struct multios_production_cold result;
    uint64_t time,version,blocks,device_mapped,logical_end,device_actual,device_limit;
    unsigned selected;
    struct extent *physical;size_t allocated;
    unsigned depth,super_seen,device_seen,closed;const char *error;
};
static int fail(char *why,size_t n,const char *message) {
    errno=EPROTO;if (why && n) snprintf(why,n,"%s",message);return -1;
}
static int number(const char *s,uint64_t *out) {
    if (!s || !*s || strlen(s)>20 || strspn(s,"0123456789")!=strlen(s)) return -1;
    errno=0;char *end;unsigned long long v=strtoull(s,&end,10);
    if (errno || *end) return -1;
    *out=v;return 0;
}
static void bad(struct xml_state *s,const char *message) {
    s->error=message;XML_StopParser(s->parser,XML_FALSE);
}
static const char *attribute(const char **attributes,const char *key) {
    for (unsigned i=0;attributes[i];i+=2) if (!strcmp(attributes[i],key)) return attributes[i+1];
    return NULL;
}
static int attributes(const char **attributes,const char *const *keys,unsigned count,int snap) {
    unsigned found=0;
    for (unsigned i=0;attributes[i];i+=2) {
        unsigned k;for (k=0;k<count;k++) if (!strcmp(attributes[i],keys[k])) break;
        if (k==count && (!snap || strcmp(attributes[i],"metadata_snap"))) return -1;
        if (k<count) found++;
    }
    return found==count ? 0 : -1;
}
static int numeric(const char **a,const char *key,uint64_t *out) { return number(attribute(a,key),out); }
static void start(void *opaque,const char *name,const char **a) {
    struct xml_state *s=opaque;
    if (!s->depth && !strcmp(name,"superblock") && !s->super_seen && !s->closed) {
        static const char *const keys[]={"uuid","time","transaction","flags","version","data_block_size","nr_data_blocks"};
        uint64_t flags,chunk,snap=0;const char *id=attribute(a,"uuid"),*snap_text=attribute(a,"metadata_snap");
        if (attributes(a,keys,7,1) || !id || strlen(id)>32 || numeric(a,"time",&s->time) ||
            numeric(a,"transaction",&s->result.transaction) || numeric(a,"flags",&flags) || numeric(a,"version",&s->version) ||
            numeric(a,"data_block_size",&chunk) || numeric(a,"nr_data_blocks",&s->blocks) ||
            (snap_text && number(snap_text,&snap)) || flags || snap || (s->version!=1 && s->version!=2) ||
            chunk!=s->profile->thin.chunk_sectors || s->blocks!=s->profile->thin.data_bytes/(chunk*512)) {
            bad(s,"cold XML superblock identity/features/recorded data geometry differ");return;
        }
        for (const char *p=id;*p;p++) if ((unsigned char)*p<32 || (unsigned char)*p>126) {
            bad(s,"cold XML metadata uuid is not printable");return;
        }
        s->super_seen=1;
    } else if (s->depth==1 && !strcmp(name,"device")) {
        static const char *const keys[]={"dev_id","mapped_blocks","transaction","creation_time","snap_time"};
        uint64_t id,transaction,created,snap;
        if (attributes(a,keys,5,0) || numeric(a,"dev_id",&id) || numeric(a,"mapped_blocks",&s->device_mapped) ||
            numeric(a,"transaction",&transaction) || numeric(a,"creation_time",&created) || numeric(a,"snap_time",&snap) ||
            transaction>s->result.transaction || created>s->time || snap>s->time) {
            bad(s,"cold XML requires exactly the existing expected LV A");return;
        }
        unsigned bit=0;
        if (id==s->profile->thin.id_a) {
            bit=1;s->selected=1;s->device_limit=s->profile->thin.sectors_a/s->profile->thin.chunk_sectors;
        } else if (s->profile->thin.id_b && id==s->profile->thin.id_b) {
            bit=2;s->selected=0;s->device_limit=s->profile->thin.sectors_b/s->profile->thin.chunk_sectors;
        }
        if (!bit || (s->device_seen&bit) || s->device_mapped>s->device_limit) {
            bad(s,"cold XML unknown/duplicate ID or per-volume geometry differs");return;
        }
        s->device_seen|=bit;s->logical_end=0;s->device_actual=0;
    } else if (s->depth==2 && (!strcmp(name,"single_mapping") || !strcmp(name,"range_mapping"))) {
        static const char *const one[]={"origin_block","data_block","time"};
        static const char *const range[]={"origin_begin","data_begin","length","time"};
        int single=!strcmp(name,"single_mapping");uint64_t logical,physical,length=1,time;
        uint64_t limit=s->device_limit;
        if (attributes(a,single ? one : range,single ? 3 : 4,0) ||
            numeric(a,single ? "origin_block" : "origin_begin",&logical) ||
            numeric(a,single ? "data_block" : "data_begin",&physical) || numeric(a,"time",&time) ||
            (!single && numeric(a,"length",&length)) || !length || logical<s->logical_end || logical>=limit ||
            length>limit-logical || physical>=s->blocks || length>s->blocks-physical || time>s->time ||
            s->result.mapping_records>=RECORDS_MAX) {
            bad(s,"cold XML mapping bounds/count/time differ");return;
        }
        size_t used=(size_t)s->result.mapping_records;
        if (used==s->allocated) {
            size_t next=s->allocated ? s->allocated*2 : 1024;if (next>RECORDS_MAX) next=RECORDS_MAX;
            void *newdata=realloc(s->physical,next*sizeof(*s->physical));
            if (!newdata) { bad(s,"bounded cold XML extent allocation failed");return; }
            s->physical=newdata;s->allocated=next;
        }
        s->physical[used]=(struct extent){physical,physical+length};
        s->result.mapping_records++;s->result.mapped_blocks+=length;s->logical_end=logical+length;
        s->device_actual+=length;
        if (s->selected) { s->result.selected_mapped_blocks+=length;s->result.selected_mapping_records++; }
    } else { bad(s,"cold XML has unknown/nested elements or hidden IDs");return; }
    s->depth++;
}
static void end(void *opaque,const char *name) {
    struct xml_state *s=opaque;
    if (!s->depth) { bad(s,"cold XML unbalanced");return; }
    s->depth--;
    if (!strcmp(name,"device") && s->device_actual!=s->device_mapped)
        bad(s,"cold XML mapped count differs from all extents");
    if (!strcmp(name,"superblock")) {
        if (s->device_seen!=(s->profile->thin.id_b ? 3u : 1u))
            bad(s,"cold XML expected selected/peer ID is missing");
        s->closed=1;
    }
}
static void text(void *opaque,const char *body,int count) {
    struct xml_state *s=opaque;
    for (int i=0;i<count;i++) if (!strchr(" \t\r\n",body[i])) { bad(s,"cold XML contains unexpected text");return; }
}
static void doctype(void *opaque,const char *name,const char *sysid,const char *pubid,int subset) {
    (void)name;(void)sysid;(void)pubid;(void)subset;bad(opaque,"cold XML DTD/entity forbidden");
}
static void instruction(void *opaque,const char *target,const char *body) {
    (void)target;(void)body;bad(opaque,"cold XML processing instruction forbidden");
}
static int compare(const void *a,const void *b) {
    const struct extent *x=a,*y=b;return x->begin<y->begin ? -1 : x->begin>y->begin;
}
static int xml_chunk(void *opaque,const char *data,size_t count) {
    struct xml_state *s=opaque;
    return XML_Parse(s->parser,data,(int)count,0)==XML_STATUS_OK ? 0 : -1;
}
struct captured { char data[4097];size_t used; };
static int capture_chunk(void *opaque,const char *data,size_t count) {
    struct captured *s=opaque;if (count>sizeof(s->data)-1-s->used) return -1;
    memcpy(s->data+s->used,data,count);s->used+=count;s->data[s->used]=0;return 0;
}
static int check_chunk(void *opaque,const char *data,size_t count) {
    (void)opaque;(void)data;return count>65536 ? -1 : 0;
}
static int64_t milliseconds(void) {
    struct timespec t;if (clock_gettime(CLOCK_MONOTONIC,&t)) return -1;
    return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}
static int run_tool(int executable,int metadata,const char *name,int geometry,
    int (*consume)(void *,const char *,size_t),void *opaque,uint64_t maximum,char *why,size_t n) {
    int output[2],error[2];
    if (pipe2(output,O_CLOEXEC)) return fail(why,n,"upstream stdout pipe unavailable");
    if (pipe2(error,O_CLOEXEC)) { close(output[0]);close(output[1]);return fail(why,n,"upstream stderr pipe unavailable"); }
    pid_t child=fork();
    if (!child) {
        close(output[0]);close(error[0]);
        if (dup2(output[1],STDOUT_FILENO)<0 || dup2(error[1],STDERR_FILENO)<0) _exit(126);
        close(output[1]);close(error[1]);
        int nullfd=open("/dev/null",O_RDONLY|O_CLOEXEC);if (nullfd<0 || dup2(nullfd,STDIN_FILENO)<0) _exit(126);close(nullfd);
        if (fcntl(metadata,F_SETFD,0)) _exit(126);
        char source[64];snprintf(source,sizeof(source),"/proc/self/fd/%d",metadata);
        char *argv[]={(char *)name,geometry ? "-f" : source,geometry ? "multios_geometry" : NULL,geometry ? source : NULL,NULL};
        char *environment[]={"PATH=/system/bin:/usr/bin:/bin","LANG=C",NULL};
        fexecve(executable,argv,environment);_exit(127);
    }
    close(output[1]);close(error[1]);
    if (child<0) { close(output[0]);close(error[0]);return fail(why,n,"upstream child unavailable"); }
    struct pollfd pipes[2]={{output[0],POLLIN,0},{error[0],POLLIN,0}};
    uint64_t total=0,errors=0;int okay=1,status=0;unsigned open_count=2;
    int64_t before=milliseconds(),deadline=before+TOOL_SECONDS*1000;
    while (open_count && okay) {
        int64_t now=milliseconds();if (before<0 || now<before || now>=deadline) { okay=0;break; }
        int polled=poll(pipes,2,(int)(deadline-now));
        if (polled<0 && errno==EINTR) continue;
        if (polled<=0) { okay=0;break; }
        for (unsigned i=0;i<2;i++) if (pipes[i].fd>=0 && pipes[i].revents) {
            char buffer[16384];ssize_t count=read(pipes[i].fd,buffer,sizeof(buffer));
            if (count<0 && errno==EINTR) continue;
            if (count<0) { okay=0;break; }
            if (!count) { close(pipes[i].fd);pipes[i].fd=-1;open_count--;continue; }
            if (i) { errors+=(uint64_t)count;if (errors>65536) okay=0; }
            else { total+=(uint64_t)count;if (total>maximum || consume(opaque,buffer,(size_t)count)) okay=0; }
        }
    }
    for (unsigned i=0;i<2;i++) if (pipes[i].fd>=0) close(pipes[i].fd);
    /* A child can close stdout/stderr and keep running: deadline also bounds wait. */
    for (;;) {
        pid_t got=waitpid(child,&status,WNOHANG);
        if (got==child) break;
        if (got<0 && errno==EINTR) continue;
        if (got<0) { okay=0;break; }
        if (!okay || milliseconds()>=deadline) {
            okay=0;kill(child,SIGKILL);while (waitpid(child,&status,0)<0 && errno==EINTR) {}break;
        }
        struct timespec short_wait={0,10000000};nanosleep(&short_wait,NULL);
    }
    if (!okay || !WIFEXITED(status) || WEXITSTATUS(status)) return fail(why,n,"bounded upstream cold tool failed; no activation");
    return 0;
}
static int tool_digest(int fd,const char *expected,char *why,size_t n) {
    struct stat st;int flags=fcntl(fd,F_GETFL);
    if (flags<0 || (flags&O_ACCMODE)!=O_RDONLY || (flags&O_PATH) || fstat(fd,&st) || !S_ISREG(st.st_mode) ||
        st.st_size<=0 || (uint64_t)st.st_size>(UINT64_C(512)<<20) || !(st.st_mode&0111) || (st.st_mode&0022))
        return fail(why,n,"pinned readonly regular upstream executable FD required");
    void *data=mmap(NULL,(size_t)st.st_size,PROT_READ,MAP_PRIVATE,fd,0);
    if (data==MAP_FAILED) return fail(why,n,"pinned tool digest mapping failed");
    unsigned char digest[32];char hex[65];multios_txn_sha256(data,(size_t)st.st_size,digest);munmap(data,(size_t)st.st_size);
    for (unsigned i=0;i<32;i++) snprintf(hex+i*2,3,"%02x",digest[i]);
    return strcmp(hex,expected) ? fail(why,n,"upstream executable digest differs from trusted profile") : 0;
}
/* Geometry output is our narrow 14-integer JSON extension, not general JSON.
 * Refuse unknown/duplicate keys, escapes, signs, floats and trailing objects. */
static const char *space(const char *p) { while (*p && strchr(" \t\r\n",*p)) p++;return p; }
static int geometry(const struct captured *capture,const struct xml_state *s,char *why,size_t n) {
    static const char *const keys[]={"schema","metadata_block_sectors","metadata_file_blocks","superblock_metadata_blocks",
        "metadata_space_map_blocks","data_space_map_blocks","transaction","data_block_sectors","version","flags",
        "metadata_snap","compat_flags","compat_ro_flags","incompat_flags"};
    uint64_t values[14]={0};unsigned seen=0;const char *p=space(capture->data);
    if (memchr(capture->data,0,capture->used) || *p++!='{') return fail(why,n,"bounded recorded geometry JSON required");
    for (;;) {
        p=space(p);if (*p!='"') return fail(why,n,"recorded geometry key required");
        const char *first=++p;while (*p && *p!='"') p++;
        if (!*p || p-first>64) return fail(why,n,"recorded geometry key exceeds bound");
        unsigned k;for (k=0;k<14;k++) if (strlen(keys[k])==(size_t)(p-first) && !memcmp(first,keys[k],(size_t)(p-first))) break;
        if (k==14 || (seen&(1u<<k))) return fail(why,n,"unknown/duplicate recorded geometry key");
        seen|=1u<<k;p=space(p+1);if (*p++!=':') return fail(why,n,"recorded geometry separator missing");
        p=space(p);first=p;while (*p>='0' && *p<='9') p++;
        if (p-first<1 || p-first>20 || (p-first>1 && *first=='0')) return fail(why,n,"recorded geometry integer required");
        char value[21];memcpy(value,first,(size_t)(p-first));value[p-first]=0;
        if (number(value,&values[k])) return fail(why,n,"recorded geometry integer overflow");
        p=space(p);if (*p=='}') { p=space(p+1);break; }
        if (*p++!=',') return fail(why,n,"recorded geometry object delimiter missing");
    }
    uint64_t blocks=s->profile->thin.metadata_bytes/4096;
    if (*p || seen!=((1u<<14)-1) || values[0]!=1 || values[1]!=8 || values[2]!=blocks || values[3]!=blocks || values[4]!=blocks ||
        values[5]!=s->blocks || values[6]!=s->result.transaction || values[7]!=s->profile->thin.chunk_sectors || values[8]!=s->version ||
        values[9] || values[10] || values[11] || values[12] || values[13])
        return fail(why,n,"exact recorded metadata/data geometry/transaction/features differ");
    return 0;
}
int multios_production_cold_check(int tool,int metadata,const struct multios_production_profile *p,
    struct multios_production_cold *out,char *why,size_t n) {
    if (!p || !out || !why || !n || !p->thin.chunk_sectors || !p->thin.sectors_a || tool<3 || metadata<3 || tool==metadata)
        return fail(why,n,"complete pinned cold context required");
    if (p->thin.sectors_a/p->thin.chunk_sectors>RECORDS_MAX)
        return fail(why,n,"complete LV exceeds cold mapping budget");
    memset(out,0,sizeof(*out));int flags=fcntl(metadata,F_GETFL);
    if (flags<0 || (flags&O_ACCMODE)!=O_RDONLY || (flags&O_PATH)) return fail(why,n,"readonly non-O_PATH metadata FD required");
    if (tool_digest(tool,p->tool_sha256,why,n)) return -1;
    /* Pin our own descriptors; exec children receive only the metadata FD. */
    int executable=fcntl(tool,F_DUPFD_CLOEXEC,10),source=fcntl(metadata,F_DUPFD_CLOEXEC,10);
    if (executable<0 || source<0) { if (executable>=0) close(executable);if (source>=0) close(source);return fail(why,n,"cold FD duplication failed"); }
    struct xml_state state={.profile=p};struct captured body={0};int rc=-1;
    state.parser=XML_ParserCreate("UTF-8");
    if (!state.parser) { fail(why,n,"Expat allocation failed");goto done; }
    XML_SetUserData(state.parser,&state);XML_SetElementHandler(state.parser,start,end);XML_SetCharacterDataHandler(state.parser,text);
    XML_SetStartDoctypeDeclHandler(state.parser,doctype);XML_SetProcessingInstructionHandler(state.parser,instruction);
    XML_SetParamEntityParsing(state.parser,XML_PARAM_ENTITY_PARSING_NEVER);
    if (run_tool(executable,source,"thin_check",0,check_chunk,NULL,65536,why,n) ||
        run_tool(executable,source,"thin_dump",0,xml_chunk,&state,XML_BYTES_MAX,why,n)) {
        if (state.error) fail(why,n,state.error);
        goto done;
    }
    if (XML_Parse(state.parser,"",0,1)!=XML_STATUS_OK || state.depth || !state.closed || !state.device_seen) {
        fail(why,n,state.error ? state.error : "complete cold upstream XML required");goto done;
    }
    if (state.result.mapping_records) qsort(state.physical,(size_t)state.result.mapping_records,sizeof(*state.physical),compare);
    for (size_t i=1;i<(size_t)state.result.mapping_records;i++) if (state.physical[i-1].end>state.physical[i].begin) {
        fail(why,n,"cold XML shared/overlapping physical mappings forbidden");goto done;
    }
    if (run_tool(executable,source,"thin_dump",1,capture_chunk,&body,4096,why,n) || geometry(&body,&state,why,n) ||
        tool_digest(executable,p->tool_sha256,why,n)) goto done;
    state.result.time=state.time;
    *out=state.result;snprintf(why,n,"real upstream full cold check/XML/recorded geometry passed; no startup grant");rc=0;
done:
    if (state.parser) XML_ParserFree(state.parser);
    free(state.physical);close(executable);close(source);return rc;
}

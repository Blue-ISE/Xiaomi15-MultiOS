/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_BLOCK_GRAPH_H
#define MULTIOS_BLOCK_GRAPH_H
#include <stddef.h>
#include <stdint.h>

#define MULTIOS_BLOCK_MAX 256u
#define MULTIOS_BLOCK_DEPS 32u
enum multios_block_kind { MULTIOS_BLOCK_DISK=1, MULTIOS_BLOCK_PARTITION=2, MULTIOS_BLOCK_DM=3, MULTIOS_BLOCK_LOOP=4 };
struct multios_block_node {
    uint64_t dev,parent,start512,sectors512;
    uint64_t deps[MULTIOS_BLOCK_DEPS];
    uint64_t backing_inode,loop_offset,loop_limit;
    uint32_t loop_flags;
    uint32_t kind,logical_bytes,mounted,read_only,active,suspended,inactive,event_nr,ndeps,opaque_backing;
    char name[128],partname[80],partuuid[64];
};
struct multios_block_snapshot { size_t count;struct multios_block_node nodes[MULTIOS_BLOCK_MAX]; };
/* Caller must bind expectations to a trusted deployment manifest. These are
 * kernel block IDs for this boot, not permanent disk/phone identities. */
struct multios_block_role {
    uint64_t dev,parent,parent_sectors512,start512,sectors512;
    uint32_t logical_bytes;
    char partname[80],partuuid[64];
};
int multios_block_audit(const struct multios_block_snapshot *snapshot,const struct multios_block_role roles[2],
                        unsigned *unrelated,char *why,size_t why_size);
/* Fixed live /sys and /proc inputs, query-only DM ioctls. No activation grant. */
int multios_block_collect(struct multios_block_snapshot *snapshot,char *why,size_t why_size);
#endif

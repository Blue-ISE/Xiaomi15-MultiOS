/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define _POSIX_C_SOURCE 200809L
#include "thin_core.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int error(char *why, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (why && size) vsnprintf(why, size, fmt, ap);
    va_end(ap);
    return -1;
}

static int number(const char *text, uint64_t *value) {
    if (!*text) return -1;
    for (const char *p = text; *p; p++)
        if (*p < '0' || *p > '9') return -1;
    errno = 0;
    char *end;
    unsigned long long n = strtoull(text, &end, 10);
    if (errno || *end) return -1;
    *value = (uint64_t)n;
    return 0;
}

static int copy(char *to, size_t size, const char *from) {
    size_t n = strlen(from);
    if (!n || n >= size) return -1;
    memcpy(to, from, n + 1);
    return 0;
}

int multios_thin_parse_profile(const char *data, size_t size, struct multios_thin_profile *out,
                              char *why, size_t why_size) {
    static const char *keys[] = {"schema", "backend", "pool_name", "pool_uuid", "metadata", "data",
        "metadata_bytes", "data_bytes", "chunk_sectors", "low_water_blocks", "id_a", "id_b",
        "sectors_a", "sectors_b"};
    if (!data || !out || !size || size > 4096 || memchr(data, 0, size))
        return error(why, why_size, "bounded non-NUL profile required");
    char buf[4097], *saved = NULL;
    memcpy(buf, data, size); buf[size] = 0;
    struct multios_thin_profile p = {0};
    unsigned seen = 0;
    for (char *line = strtok_r(buf, "\n", &saved); line; line = strtok_r(NULL, "\n", &saved)) {
        size_t n = strlen(line);
        if (n && line[n - 1] == '\r') line[--n] = 0;
        if (!*line || *line == '#') continue;
        char *eq = strchr(line, '=');
        if (!eq || eq == line || !eq[1] || strchr(eq + 1, '='))
            return error(why, why_size, "invalid profile assignment");
        *eq++ = 0;
        unsigned field;
        for (field = 0; field < sizeof(keys)/sizeof(keys[0]); field++)
            if (!strcmp(line, keys[field])) break;
        if (field == sizeof(keys)/sizeof(keys[0]) || (seen & (1u << field)))
            return error(why, why_size, "unknown or duplicate profile key: %s", line);
        seen |= 1u << field;
        uint64_t v = 0;
        if ((field == 0 || field >= 6) && number(eq, &v))
            return error(why, why_size, "invalid/overflow integer: %s", line);
        switch (field) {
        case 0: if (v != 1) return error(why, why_size, "unknown schema"); break;
        case 1: if (strcmp(eq, "ram-loop-v1")) return error(why, why_size, "unsupported device provider"); break;
        case 2: if (copy(p.pool_name, sizeof(p.pool_name), eq)) return error(why, why_size, "pool name too long"); break;
        case 3: if (copy(p.pool_uuid, sizeof(p.pool_uuid), eq)) return error(why, why_size, "pool UUID too long"); break;
        case 4: if (copy(p.metadata, sizeof(p.metadata), eq)) return error(why, why_size, "metadata path too long"); break;
        case 5: if (copy(p.data, sizeof(p.data), eq)) return error(why, why_size, "data path too long"); break;
        case 6: p.metadata_bytes = v; break;
        case 7: p.data_bytes = v; break;
        case 8: if (v > UINT32_MAX) return error(why, why_size, "chunk overflow"); p.chunk_sectors = (uint32_t)v; break;
        case 9: p.low_water_blocks = v; break;
        case 10: if (v > 0xffffff) return error(why, why_size, "thin ID overflow"); p.id_a = (uint32_t)v; break;
        case 11: if (v > 0xffffff) return error(why, why_size, "thin ID overflow"); p.id_b = (uint32_t)v; break;
        case 12: p.sectors_a = v; break;
        case 13: p.sectors_b = v; break;
        default: return error(why, why_size, "unhandled profile field");
        }
    }
    if (seen != (1u << 14) - 1) return error(why, why_size, "incomplete profile");
    if (strncmp(p.pool_name, "multios_", 8) || strlen(p.pool_name) <= 8)
        return error(why, why_size, "reserved pool-name prefix required");
    for (const char *s = p.pool_name; *s; s++)
        if (!isalnum((unsigned char)*s) && *s != '_' && *s != '-')
            return error(why, why_size, "unsafe pool name");
    if (strlen(p.pool_uuid) != 28 || strncmp(p.pool_uuid, "MULTIOS-LAB-", 12) ||
            strspn(p.pool_uuid + 12, "0123456789abcdef") != 16)
        return error(why, why_size, "explicit lab identity required");
    if (strcmp(p.metadata, "/dev/loop1") || strcmp(p.data, "/dev/loop0"))
        return error(why, why_size, "RAM provider requires exact distinct loop roles");
    if (p.metadata_bytes < (4u << 20) || p.metadata_bytes > (UINT64_C(16) << 30) || p.metadata_bytes % 4096)
        return error(why, why_size, "invalid metadata geometry");
    if (p.chunk_sectors < 128 || p.chunk_sectors > 2097152 || p.chunk_sectors % 128)
        return error(why, why_size, "invalid thin block size");
    uint64_t block = (uint64_t)p.chunk_sectors * 512;
    if (p.data_bytes < (16u << 20) || p.data_bytes > (UINT64_C(16) << 40) || p.data_bytes % block)
        return error(why, why_size, "invalid data geometry");
    if (!p.low_water_blocks || p.low_water_blocks >= p.data_bytes / block)
        return error(why, why_size, "invalid low-water mark");
    if (!p.id_a || !p.id_b || p.id_a == p.id_b)
        return error(why, why_size, "distinct nonzero thin IDs required");
    if (!p.sectors_a || !p.sectors_b || p.sectors_a % 8 || p.sectors_b % 8 ||
            p.sectors_a > (UINT64_C(1) << 45) || p.sectors_b > (UINT64_C(1) << 45))
        return error(why, why_size, "invalid virtual geometry");
    /* Virtual lengths may exceed physical space: dynamic sharing is intentional. */
    *out = p;
    return 0;
}

static int fraction(char *text, uint64_t *used, uint64_t *total) {
    char *slash = strchr(text, '/');
    if (!slash || strchr(slash + 1, '/')) return -1;
    *slash++ = 0;
    return number(text, used) || number(slash, total) || !*total || *used > *total ? -1 : 0;
}

int multios_thin_parse_status(const char *text, const struct multios_thin_profile *p,
                             struct multios_thin_status *out, char *why, size_t why_size) {
    if (!text || !p || !out || strlen(text) > 1024)
        return error(why, why_size, "bounded status required");
    char buf[1025], *saved = NULL, *fields[9];
    strcpy(buf, text);
    unsigned count = 0;
    for (char *s = strtok_r(buf, " \t\r\n", &saved); s; s = strtok_r(NULL, " \t\r\n", &saved)) {
        if (count == 9) return error(why, why_size, "unexpected status fields");
        fields[count++] = s;
    }
    if (count != 9) return error(why, why_size, "incomplete/failed pool status");
    struct multios_thin_status s = {0};
    uint64_t held;
    if (number(fields[0], &s.transaction) || fraction(fields[1], &s.metadata_used, &s.metadata_total) ||
            fraction(fields[2], &s.data_used, &s.data_total) ||
            (strcmp(fields[3], "-") && number(fields[3], &held)) ||
            number(fields[8], &s.metadata_low_water))
        return error(why, why_size, "invalid counters/status");
    if (strcmp(fields[4], "rw") && strcmp(fields[4], "ro") && strcmp(fields[4], "out_of_data_space"))
        return error(why, why_size, "unknown pool mode");
    if (strcmp(fields[5], "discard_passdown") && strcmp(fields[5], "no_discard_passdown"))
        return error(why, why_size, "unknown discard policy");
    if (strcmp(fields[6], "error_if_no_space") && strcmp(fields[6], "queue_if_no_space"))
        return error(why, why_size, "unknown space policy");
    if (strcmp(fields[7], "-") && strcmp(fields[7], "needs_check"))
        return error(why, why_size, "unknown metadata state");
    uint64_t block = (uint64_t)p->chunk_sectors * 512;
    if (!block || s.data_total != p->data_bytes / block || s.metadata_total > p->metadata_bytes / 4096)
        return error(why, why_size, "pool geometry differs from profile");
    strcpy(s.mode, fields[4]);
    s.discard_passdown = !strcmp(fields[5], "discard_passdown");
    s.error_if_no_space = !strcmp(fields[6], "error_if_no_space");
    s.needs_check = !strcmp(fields[7], "needs_check");
    s.data_free_bytes = (s.data_total - s.data_used) * block;
    s.metadata_free_bytes = (s.metadata_total - s.metadata_used) * 4096;
    *out = s;
    return 0;
}

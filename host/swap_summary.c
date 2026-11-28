/* SPDX-License-Identifier: GPL-3.0-or-later
 * Read-only POSIX presentation of the provider's Common V2 media operations.
 * Only SWAP.so interprets disk bytes. The host opens one descriptor and uses
 * its geometry for the entire request, including the physical allocation map.
 */
#include "swap_native.h"
#include <infiltratr/arithmetic.h>
#include <infiltratr/filesystem_media_v2.h>
#include <infiltratr/posix_io.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

extern const IfsFsModuleApiV2 *infiltrator_filesystem_api_v2(void);

static void ld_swap_error(char *error, size_t error_size, const char *message)
{
    if (error != NULL && error_size != 0U)
        (void)snprintf(error, error_size, "%s", message);
}

static void ld_swap_errno_error(char *error, size_t error_size,
                                const char *operation)
{
    if (error != NULL && error_size != 0U)
        (void)snprintf(error, error_size, "%s: %s", operation, strerror(errno));
}

static int read_at(void *context, uint64_t offset, void *destination, uint32_t length)
{
    return infiltratr_pread_full(*(const int *)context, destination, length, offset);
}

static void *allocate(void *context, size_t count)
{
    (void)context;
    return malloc(count);
}

static void release(void *context, void *memory)
{
    (void)context;
    free(memory);
}

/* The header and trailing space are also reserved. Restrict the requested
 * interval to managed data units before converting reserved runs to pages. */
static int read_bad_pages(const IfsFsVolumeMediaOpsV2 *ops,
                          const IfsFsMediaTargetV2 *target, LdSwapSummary *s)
{
    if (!s->bad_page_count) return IFS_FS_OK;
    if ((uint64_t)s->bad_page_count * sizeof(*s->bad_pages) > SIZE_MAX) return IFS_FS_NO_MEMORY;
    s->bad_pages = malloc((size_t)s->bad_page_count * sizeof(*s->bad_pages));
    if (!s->bad_pages) return IFS_FS_NO_MEMORY;
    uint64_t cursor = s->page_size;
    uint32_t found = 0;
    while (cursor < s->filesystem_bytes) {
        IfsFsAllocationRangeV2 ranges[32];
        uint32_t count = 0;
        int rc = ops->map(target, cursor, ranges, 32, &count);
        if (rc != IFS_FS_OK) return rc;
        if (!count || count > 32) return IFS_FS_CORRUPT;
        for (uint32_t i = 0; i < count && cursor < s->filesystem_bytes; ++i) {
            const IfsFsAllocationRangeV2 *r = &ranges[i];
            if (r->physical_offset != cursor || !r->length ||
                r->length > s->filesystem_bytes - cursor || r->length % s->page_size)
                return IFS_FS_CORRUPT;
            uint64_t end = cursor + r->length;
            if (r->state == IFS_FS_SPACE_RESERVED) {
                for (uint64_t offset = cursor; offset < end; offset += s->page_size) {
                    if (found == s->bad_page_count) return IFS_FS_CORRUPT;
                    s->bad_pages[found++] = (uint32_t)(offset / s->page_size);
                }
            }
            cursor = end;
        }
    }
    return found == s->bad_page_count ? IFS_FS_OK : IFS_FS_CORRUPT;
}

int ld_swap_read_summary(const char *path, LdSwapSummary *s, char *error, size_t error_size)
{
    if (!path || !s) {
        ld_swap_error(error, error_size, "invalid swap summary request");
        return -1;
    }
    memset(s, 0, sizeof(*s));
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) { ld_swap_errno_error(error, error_size, "open"); return -1; }
    struct stat st;
    int rc = IFS_FS_IO_ERROR;
    IfsFsHostRuntimeV2 host = {
        .abi_version = IFS_FS_HOST_ABI_V2, .structure_bytes = sizeof(host),
        .capabilities = IFS_FS_HOST_READ_ONLY, .logical_sector_bytes = 512,
        .physical_sector_bytes = 512, .maximum_transfer_bytes = 1024 * 1024,
        .context = &fd, .read_at = read_at, .allocate = allocate, .release = release
    };
    if (fstat(fd, &st) < 0) goto done;
    s->regular_file = S_ISREG(st.st_mode);
    if (s->regular_file && st.st_size > 0) host.volume_bytes = (uint64_t)st.st_size;
    else if (S_ISBLK(st.st_mode)) {
        if (ioctl(fd, BLKGETSIZE64, &host.volume_bytes) < 0 ||
            ioctl(fd, BLKSSZGET, &host.logical_sector_bytes) < 0 ||
            ioctl(fd, BLKPBSZGET, &host.physical_sector_bytes) < 0) goto done;
    } else { rc = IFS_FS_INVALID; goto done; }

    const IfsFsVolumeMediaOpsV2 *ops = ifs_fs_volume_media_v2(infiltrator_filesystem_api_v2());
    if (!ops || !ops->inspect || !ops->map) { rc = IFS_FS_UNSUPPORTED; goto done; }
    IfsFsMediaTargetV2 target = {&host, 0};
    IfsFsMediaInfoV2 info = {.structure_bytes = sizeof(info)};
    rc = ops->inspect(&target, &info);
    if (rc != IFS_FS_OK) goto done;
    if (!info.unit_bytes || info.managed_bytes < info.unit_bytes ||
        info.managed_bytes > host.volume_bytes || info.managed_bytes % info.unit_bytes ||
        info.managed_bytes / info.unit_bytes - 1 > UINT32_MAX ||
        info.unusable_units > UINT32_MAX || info.label_bytes > sizeof(s->label)) {
        rc = IFS_FS_CORRUPT;
        goto done;
    }
    target.variant = info.variant;
    s->format = (info.flags & IFS_FS_MEDIA_HAS_LABEL) ? LD_SWAP_FORMAT_CURRENT : LD_SWAP_FORMAT_LEGACY;
    s->version = (uint32_t)s->format;
    s->little_endian = info.byte_order == IFS_FS_MEDIA_ORDER_LITTLE;
    s->container_bytes = host.volume_bytes;
    s->filesystem_bytes = info.managed_bytes;
    s->outside_bytes = host.volume_bytes - info.managed_bytes;
    s->page_size = info.unit_bytes;
    s->filesystem_pages = info.managed_bytes / info.unit_bytes;
    s->last_page = (uint32_t)(s->filesystem_pages - 1);
    s->usable_pages = info.usable_bytes / info.unit_bytes;
    s->bad_page_count = (uint32_t)info.unusable_units;
    s->label_length = info.label_bytes;
    memcpy(s->label, info.label, s->label_length);
    s->uuid_present = (info.flags & IFS_FS_MEDIA_HAS_UUID) != 0;
    memcpy(s->uuid, info.uuid, sizeof(s->uuid));
    rc = read_bad_pages(ops, &target, s);
done:
    close(fd);
    if (rc != IFS_FS_OK) {
        ld_swap_summary_destroy(s);
        if (error && error_size) snprintf(error, error_size, "reading swap media failed (%d)", rc);
        return -1;
    }
    if (error && error_size) error[0] = 0;
    return 0;
}

void ld_swap_summary_destroy(LdSwapSummary *summary)
{
    if (summary == NULL)
        return;
    free(summary->bad_pages);
    memset(summary, 0, sizeof(*summary));
}

bool ld_swap_probe(const char *path)
{
    LdSwapSummary summary;
    const int result = ld_swap_read_summary(path, &summary, NULL, 0U);
    if (result == 0)
        ld_swap_summary_destroy(&summary);
    return result == 0;
}

const char *ld_swap_format_name(const LdSwapSummary *summary)
{
    if (summary == NULL)
        return "unknown";
    return summary->format == LD_SWAP_FORMAT_CURRENT ? "linux-v1" : "linux-v0-legacy";
}

const char *ld_swap_byte_order_name(const LdSwapSummary *summary)
{
    if (summary == NULL || summary->format != LD_SWAP_FORMAT_CURRENT)
        return "unknown";
    return summary->little_endian ? "little" : "big";
}

void ld_swap_uuid_string(const LdSwapSummary *summary, char output[37])
{
    if (output == NULL)
        return;
    output[0] = '\0';
    if (summary == NULL || !summary->uuid_present)
        return;
    (void)snprintf(output, 37,
                   "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                   summary->uuid[0], summary->uuid[1], summary->uuid[2], summary->uuid[3],
                   summary->uuid[4], summary->uuid[5], summary->uuid[6], summary->uuid[7],
                   summary->uuid[8], summary->uuid[9], summary->uuid[10], summary->uuid[11],
                   summary->uuid[12], summary->uuid[13], summary->uuid[14], summary->uuid[15]);
}

static size_t ld_swap_lower_bound(const uint32_t *values, size_t count,
                                  uint64_t needle)
{
    size_t low = 0U;
    size_t high = count;
    while (low < high) {
        const size_t middle = low + (high - low) / 2U;
        if ((uint64_t)values[middle] < needle)
            low = middle + 1U;
        else
            high = middle;
    }
    return low;
}

uint64_t ld_swap_bad_pages_in_range(const LdSwapSummary *summary,
                                    uint64_t start_page,
                                    uint64_t end_page)
{
    if (summary == NULL || summary->bad_pages == NULL ||
        end_page <= start_page)
        return 0U;
    const size_t count = (size_t)summary->bad_page_count;
    const size_t first = ld_swap_lower_bound(summary->bad_pages, count, start_page);
    const size_t last = ld_swap_lower_bound(summary->bad_pages, count, end_page);
    return (uint64_t)(last - first);
}

static void ld_swap_decode_proc_path(const char *source, char *target,
                                     size_t target_size)
{
    size_t in = 0U;
    size_t out = 0U;
    if (target_size == 0U)
        return;
    while (source[in] != '\0' && out + 1U < target_size) {
        if (source[in] == '\\' && source[in + 1U] >= '0' && source[in + 1U] <= '7' &&
            source[in + 2U] >= '0' && source[in + 2U] <= '7' &&
            source[in + 3U] >= '0' && source[in + 3U] <= '7') {
            const unsigned int value =
                (unsigned int)(source[in + 1U] - '0') * 64U +
                (unsigned int)(source[in + 2U] - '0') * 8U +
                (unsigned int)(source[in + 3U] - '0');
            target[out++] = (char)value;
            in += 4U;
        } else {
            target[out++] = source[in++];
        }
    }
    target[out] = '\0';
}

static void ld_swap_resolve_path(const char *path, char *resolved,
                                 size_t resolved_size)
{
    char real[PATH_MAX];
    if (realpath(path, real) != NULL) {
        (void)snprintf(resolved, resolved_size, "%s", real);
        return;
    }
    (void)snprintf(resolved, resolved_size, "%s", path);
}

int ld_swap_runtime_usage(const char *path, const char *proc_swaps_path,
                          LdSwapRuntimeUsage *usage,
                          char *error, size_t error_size)
{
    if (path == NULL || usage == NULL) {
        ld_swap_error(error, error_size, "invalid swap runtime-usage request");
        return -1;
    }
    memset(usage, 0, sizeof(*usage));
    usage->priority = 0;
    if (proc_swaps_path == NULL)
        proc_swaps_path = "/proc/swaps";

    FILE *file = fopen(proc_swaps_path, "r");
    if (file == NULL) {
        if (error != NULL && error_size != 0U)
            error[0] = '\0';
        return 0;
    }

    char wanted[PATH_MAX];
    ld_swap_resolve_path(path, wanted, sizeof(wanted));
    char *line = NULL;
    size_t capacity = 0U;
    if (getline(&line, &capacity, file) < 0) {
        free(line);
        (void)fclose(file);
        if (error != NULL && error_size != 0U)
            error[0] = '\0';
        return 0;
    }
    int found = 0;
    while (getline(&line, &capacity, file) >= 0) {
        char encoded_path[PATH_MAX];
        char type[LD_SWAP_PROC_TYPE_BYTES];
        unsigned long long total_kib = 0ULL;
        unsigned long long used_kib = 0ULL;
        int priority = 0;
        if (sscanf(line, "%4095s %31s %llu %llu %d",
                   encoded_path, type, &total_kib, &used_kib, &priority) != 5)
            continue;

        char decoded_path[PATH_MAX];
        char candidate[PATH_MAX];
        ld_swap_decode_proc_path(encoded_path, decoded_path, sizeof(decoded_path));
        ld_swap_resolve_path(decoded_path, candidate, sizeof(candidate));
        if (strcmp(candidate, wanted) != 0)
            continue;
        uint64_t total_bytes = 0U;
        uint64_t used_bytes = 0U;
        if (!infiltratr_u64_multiply_checked((uint64_t)total_kib, 1024U,
                                             &total_bytes) ||
            !infiltratr_u64_multiply_checked((uint64_t)used_kib, 1024U,
                                             &used_bytes)) {
            free(line);
            (void)fclose(file);
            ld_swap_error(error, error_size, "swap runtime usage overflows byte counter");
            return -1;
        }
        usage->active = true;
        usage->total_bytes = total_bytes;
        usage->used_bytes = used_bytes;
        if (usage->used_bytes > usage->total_bytes)
            usage->used_bytes = usage->total_bytes;
        usage->priority = priority;
        (void)snprintf(usage->type, sizeof(usage->type), "%s", type);
        found = 1;
        break;
    }
    free(line);
    (void)fclose(file);
    if (error != NULL && error_size != 0U)
        error[0] = '\0';
    return found;
}

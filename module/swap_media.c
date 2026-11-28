/* SPDX-License-Identifier: GPL-3.0-or-later
 * Offline volume operations on the canonical Common V2 VOLUME tail. Every
 * invocation reads its own snapshot. Only the host owns the exclusion lease.
 */
#include "swap_internal.h"
#include <string.h>

static uint64_t managed(const SwapArea *a)
{
    return ((uint64_t)a->last + 1) * a->page;
}

static uint32_t lower_bound(const uint32_t *values, uint32_t count, uint32_t n)
{
    uint32_t lo = 0, hi = count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (values[mid] < n) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

int swap_inspect(const IfsFsMediaTargetV2 *target, IfsFsMediaInfoV2 *info)
{
    if (!info || info->structure_bytes < sizeof(*info)) return IFS_FS_INVALID;
    *info = (IfsFsMediaInfoV2){.structure_bytes=sizeof(*info)};
    SwapArea a;
    int rc = swap_open(target, &a, 0, 0);
    if (rc != IFS_FS_OK) return rc;
    info->variant = a.variant;
    info->unit_bytes = a.page;
    info->managed_bytes = managed(&a);
    info->unusable_units = a.bad_count;
    info->usable_bytes = ((uint64_t)a.last - a.bad_count) * a.page;
    if (a.host->capabilities & IFS_FS_HOST_EXCLUSIVE) {
        info->flags |= IFS_FS_MEDIA_HAS_FREE;
        info->free_bytes = info->usable_bytes;
    }
    if (a.variant & SWAP_V0) {
        info->byte_order = a.bitmap_xor ? IFS_FS_MEDIA_ORDER_BIG : IFS_FS_MEDIA_ORDER_LITTLE;
    } else {
        info->byte_order = a.variant & SWAP_BIG ? IFS_FS_MEDIA_ORDER_BIG : IFS_FS_MEDIA_ORDER_LITTLE;
        const uint8_t *label = a.header + SWAP_LABEL;
        while (info->label_bytes < SWAP_LABEL_BYTES && label[info->label_bytes])
            ++info->label_bytes;
        memcpy(info->label, label, info->label_bytes);
        info->flags |= IFS_FS_MEDIA_HAS_LABEL;
        memcpy(info->uuid, a.header + SWAP_UUID, sizeof(info->uuid));
        const uint8_t zero[16] = {0};
        if (memcmp(info->uuid, zero, sizeof(zero))) info->flags |= IFS_FS_MEDIA_HAS_UUID;
    }
    swap_close(&a);
    return IFS_FS_OK;
}

/* Return an entire equal-state run without walking a v1 extent page by page.
 * A header-only virtual host can represent the maximum 2^32-page area. A
 * v0 bitmap is bounded to one on-media page irrespective of container size. */
static IfsFsAllocationRangeV2 range_at(const SwapArea *a, uint64_t at)
{
    uint64_t end;
    uint32_t state = IFS_FS_SPACE_RESERVED;
    if (at < a->page) end = a->page;
    else if (at >= managed(a)) end = a->host->volume_bytes;
    else {
        uint32_t n = (uint32_t)(at / a->page);
        uint64_t next = (uint64_t)n + 1;
        int usable;
        if (a->variant & SWAP_V0) {
            usable = swap_available(a, n);
            while (next <= a->last && swap_available(a, (uint32_t)next) == usable) ++next;
        } else {
            uint32_t pos = lower_bound(a->bad, a->bad_count, n);
            usable = pos == a->bad_count || a->bad[pos] != n;
            if (usable) next = pos == a->bad_count ? (uint64_t)a->last + 1 : a->bad[pos];
            else while (++pos < a->bad_count && a->bad[pos] == next) ++next;
        }
        if (usable) state = (a->host->capabilities & IFS_FS_HOST_EXCLUSIVE) ?
                              IFS_FS_SPACE_FREE : IFS_FS_SPACE_UNKNOWN;
        end = next * a->page;
    }
    return (IfsFsAllocationRangeV2){at, end-at, state, 0};
}

int swap_map(const IfsFsMediaTargetV2 *target, uint64_t at,
             IfsFsAllocationRangeV2 *ranges, uint32_t capacity, uint32_t *written)
{
    if (!written) return IFS_FS_INVALID;
    *written = 0;
    if (!ranges || !capacity) return IFS_FS_INVALID;
    SwapArea a;
    int rc = swap_open(target, &a, 0, 0);
    if (rc != IFS_FS_OK) return rc;
    uint64_t size = a.host->volume_bytes;
    if (at > size) rc = IFS_FS_INVALID;
    else if (at == size) rc = IFS_FS_END;
    else while (*written < capacity && at < size) {
        if (swap_cancelled(a.host)) { *written = 0; rc = IFS_FS_BUSY; break; }
        IfsFsAllocationRangeV2 r = range_at(&a, at);
        ranges[(*written)++] = r;
        at += r.length;
    }
    swap_close(&a);
    return rc;
}

int swap_check(const IfsFsMediaTargetV2 *target, uint64_t *errors)
{
    if (!errors) return IFS_FS_INVALID;
    *errors = 0;
    SwapArea a;
    int rc = swap_open(target, &a, 0, 1);
    if (rc != IFS_FS_OK) {
        if (rc == IFS_FS_CORRUPT) *errors = 1;
        return rc;
    }
    *errors = a.errors;
    swap_close(&a);
    return *errors ? IFS_FS_CORRUPT : IFS_FS_OK;
}

/* The preimage is retained for I/O rollback. Every exit via finish releases
 * the input image, its separately allocated index and the preimage. */
static int begin(const IfsFsMediaTargetV2 *t, SwapArea *a, uint8_t **before, int repair)
{
    int rc = repair ? swap_open_held(t, a, 1, 1) : swap_open(t, a, 1, 0);
    if (rc != IFS_FS_OK) return rc;
    *before = a->host->allocate(a->host->context, a->page);
    if (!*before) { swap_close(a); return IFS_FS_NO_MEMORY; }
    memcpy(*before, a->header, a->page);
    return IFS_FS_OK;
}

static int finish(SwapArea *a, uint8_t *before, int rc)
{
    if (rc == IFS_FS_OK) rc = swap_update(a, before);
    a->host->release(a->host->context, before);
    swap_close(a);
    return rc;
}

int swap_label(const IfsFsMediaTargetV2 *t, const uint8_t *label, uint32_t bytes)
{
    if (bytes > SWAP_LABEL_BYTES || (bytes && (!label || memchr(label, 0, bytes))))
        return IFS_FS_INVALID;
    SwapArea a;
    uint8_t *before;
    int rc = begin(t, &a, &before, 0);
    if (rc != IFS_FS_OK) return rc;
    if (a.variant & SWAP_V0) rc = IFS_FS_UNSUPPORTED;
    else {
        memset(a.header + SWAP_LABEL, 0, SWAP_LABEL_BYTES);
        if (bytes) memcpy(a.header + SWAP_LABEL, label, bytes);
    }
    return finish(&a, before, rc);
}

/* UUID octets retain display order on both endian variants. Updating this
 * identity uses the same durable undo and publication path as a label edit,
 * retaining the boot area, bad-page table, label and inactive payload. */
int swap_uuid(const IfsFsMediaTargetV2 *t, const uint8_t uuid[16])
{
    if (!uuid) return IFS_FS_INVALID;
    SwapArea a;
    uint8_t *before;
    int rc = begin(t, &a, &before, 0);
    if (rc != IFS_FS_OK) return rc;
    if (a.variant & SWAP_V0) rc = IFS_FS_UNSUPPORTED;
    else memcpy(a.header + SWAP_UUID, uuid, 16);
    return finish(&a, before, rc);
}

static int repair_held(const IfsFsMediaTargetV2 *t, uint64_t *repairs)
{
    if (!repairs) return IFS_FS_INVALID;
    *repairs = 0;
    uint64_t recovered = 0;
    int recovery = swap_recover_pending(t, &recovered);
    if (recovery != IFS_FS_OK) return recovery;
    SwapArea a;
    uint8_t *before;
    int rc = begin(t, &a, &before, 1);
    if (rc != IFS_FS_OK) return rc;
    uint32_t fixed = a.errors;
    if (fixed) {
        for (uint32_t i = 0; i < a.bad_count; ++i)
            swap_store(&a, a.header + SWAP_TABLE + 4u*i, a.bad[i]);
        swap_store(&a, a.header + 1032, a.bad_count);
    }
    rc = finish(&a, before, IFS_FS_OK);
    if (rc == IFS_FS_OK) *repairs = recovered + fixed;
    return rc;
}

int swap_repair(const IfsFsMediaTargetV2 *t, uint64_t *repairs)
{
    if (!repairs) return IFS_FS_INVALID;
    *repairs = 0;
    SwapLease lease = {0};
    int rc = swap_enter(&lease, t ? t->host : NULL, 1);
    if (rc != IFS_FS_OK) return rc;
    rc = repair_held(t, repairs);
    swap_leave(&lease);
    return rc;
}

int swap_resize(const IfsFsMediaTargetV2 *t, uint64_t bytes)
{
    SwapArea a;
    uint8_t *before;
    int rc = begin(t, &a, &before, 0);
    if (rc != IFS_FS_OK) return rc;
    uint64_t count = bytes / a.page;
    if (bytes % a.page || count < 2 || bytes > a.host->volume_bytes || count-1 > UINT32_MAX)
        return finish(&a, before, IFS_FS_INVALID);
    uint32_t last = (uint32_t)(count-1);
    if (last == a.last) return finish(&a, before, IFS_FS_OK);
    if (a.variant & SWAP_V0) {
        if (count > swap_bitmap_limit(&a)) return finish(&a, before, IFS_FS_NO_SPACE);
        /* v0 has no explicit length field. A clear final bit describes a
         * shorter managed area. Never turn a known interior bad slot good
         * merely to make a requested shrink appear successful. */
        if (last < a.last && !swap_available(&a, last))
            return finish(&a, before, IFS_FS_UNSUPPORTED);
        uint32_t first = last < a.last ? last+1 : a.last+1;
        uint32_t end = last < a.last ? a.last : last;
        for (uint32_t n = first; n <= end; ++n) swap_bit(&a, n, last > a.last);
        if (!swap_available(&a, last)) rc = IFS_FS_UNSUPPORTED;
    } else {
        if (last < a.last) {
            uint32_t keep = lower_bound(a.bad, a.bad_count, last+1);
            if (keep >= last) return finish(&a, before, IFS_FS_NO_SPACE);
            /* Only the entries outside the new address space cease to
             * apply. Retain every still-addressable retired slot. */
            if (keep != a.bad_count) {
                for (uint32_t i=0; i < keep; ++i)
                    swap_store(&a, a.header + SWAP_TABLE + 4u*i, a.bad[i]);
                swap_store(&a, a.header + 1032, keep);
            }
        }
        swap_store(&a, a.header + 1028, last);
    }
    return finish(&a, before, rc);
}

int swap_retire(const IfsFsMediaTargetV2 *t, uint64_t at, uint64_t bytes)
{
    SwapArea a;
    uint8_t *before;
    int rc = begin(t, &a, &before, 0);
    if (rc != IFS_FS_OK) return rc;
    uint64_t bound = managed(&a);
    if (a.variant & SWAP_V0) {
        uint64_t limit = (uint64_t)swap_bitmap_limit(&a) * a.page;
        bound = limit < a.host->volume_bytes ? limit : a.host->volume_bytes;
    }
    if (!bytes || !at || at % a.page || bytes % a.page || at > bound || bytes > bound-at)
        return finish(&a, before, IFS_FS_INVALID);
    uint32_t first = (uint32_t)(at / a.page);
    uint64_t end = (at+bytes)/a.page;
    if (a.variant & SWAP_V0) {
        uint32_t removed = 0;
        for (uint32_t n = first; n < end; ++n) {
            removed += (uint32_t)swap_available(&a, n);
            swap_bit(&a, n, 0);
        }
        if (removed == a.last-a.bad_count) rc = IFS_FS_NO_SPACE;
    } else {
        uint32_t lo = lower_bound(a.bad, a.bad_count, first);
        uint32_t hi = end > UINT32_MAX ? a.bad_count : lower_bound(a.bad, a.bad_count, (uint32_t)end);
        uint64_t added = end-first - (hi-lo);
        uint64_t count = a.bad_count + added;
        if (count >= a.last || count > (a.page - SWAP_TABLE - SWAP_MAGIC)/4)
            rc = IFS_FS_NO_SPACE;
        else if (added) {
            /* Keep the foreign table order. Append only newly retired slots.
             * The preflight above also bounds this loop at table capacity. */
            uint32_t index = a.bad_count, existing = lo;
            for (uint64_t n = first; n < end; ++n) {
                if (existing < hi && a.bad[existing] == n) { ++existing; continue; }
                swap_store(&a, a.header + SWAP_TABLE + 4u*index++, (uint32_t)n);
            }
            swap_store(&a, a.header + 1032, (uint32_t)count);
        }
    }
    return finish(&a, before, rc);
}

int swap_trim(const IfsFsMediaTargetV2 *t, uint64_t at, uint64_t bytes)
{
    SwapArea a;
    int rc = swap_open(t, &a, 1, 0);
    if (rc != IFS_FS_OK) return rc;
    const IfsFsHostRuntimeV2 *h = a.host;
    if (!(h->capabilities & IFS_FS_HOST_DISCARD)) rc = IFS_FS_UNSUPPORTED;
    else if (!bytes || at % h->logical_sector_bytes || bytes % h->logical_sector_bytes ||
             at >= managed(&a) || bytes > managed(&a)-at) rc = IFS_FS_INVALID;
    else {
        IfsFsAllocationRangeV2 r = range_at(&a, at);
        if (r.state != IFS_FS_SPACE_FREE || r.length < bytes) rc = IFS_FS_ACCESS;
        else if (swap_cancelled(h)) rc = IFS_FS_BUSY;
        else if (h->discard(h->context, at, bytes) || h->flush(h->context)) rc = IFS_FS_IO_ERROR;
    }
    swap_close(&a);
    return rc;
}

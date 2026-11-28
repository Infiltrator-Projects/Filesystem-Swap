/* SPDX-License-Identifier: GPL-3.0-or-later
 * A valid, exclusively leased swap area always has at least one usable page.
 * Offline maintenance borrows one such page, saving the preimage and a CRC
 * there before it touches the primary header. Native media need no extension
 * at rest. Cold recovery runs only on an explicit writable repair request.
 */
#include "swap_internal.h"
#include <infiltratr/endian.h>
#include <string.h>

enum { STABLE = 'r', UNDO = 't' };
static const uint8_t v0_magic[] = "SWAP-SPACE", v1_magic[] = "SWAPSPACE2";
static const uint8_t backup_magic[] = "SUndo1";

int swap_pending(const uint8_t *magic)
{
    return (magic[0] == STABLE || magic[0] == UNDO) &&
           (!memcmp(magic+5, v0_magic+5, 5) || !memcmp(magic+5, v1_magic+5, 5));
}

static int write_durable(const IfsFsHostRuntimeV2 *h, uint64_t at, const void *p, uint32_t n)
{
    int rc = ifs_fs_host_write_bytes_v2(h, at, p, n);
    if (rc != IFS_FS_OK) return rc;
    return h->flush(h->context) ? IFS_FS_IO_ERROR : IFS_FS_OK;
}

static uint32_t crc32(uint32_t crc, const uint8_t *p, uint32_t n)
{
    while (n--) {
        crc ^= *p++;
        for (unsigned bit=0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (0u-(crc & 1u)));
    }
    return crc;
}

static uint32_t checksum(const uint8_t *header, uint32_t page, uint32_t slot,
                         const uint8_t *native)
{
    uint8_t geometry[8];
    infiltratr_store_le32(geometry, page);
    infiltratr_store_le32(geometry+4, slot);
    uint32_t crc = crc32(UINT32_MAX, geometry, sizeof(geometry));
    crc = crc32(crc, native, SWAP_MAGIC);
    return ~crc32(crc, header, page-SWAP_MAGIC);
}

/* During the STABLE phase the body is complete. During UNDO the backup
 * and its locator are durable. Rewriting four locator bytes cannot expose a
 * mixed header because a phase change modifies just one byte and is flushed
 * separately. The last five signature bytes identify the original format
 * throughout, even if the pointer write tears at any byte boundary. */
static int sign_stable(const IfsFsHostRuntimeV2 *h, uint32_t page, const uint8_t *native)
{
    uint32_t at = page-SWAP_MAGIC;
    const uint8_t marker = STABLE;
    int rc = write_durable(h, at, &marker, 1);
    if (rc == IFS_FS_OK) rc = write_durable(h, at+1, native+1, 4);
    if (rc == IFS_FS_OK) rc = write_durable(h, at, native, 1);
    return rc;
}

static int recover_at(const IfsFsHostRuntimeV2 *h, uint32_t page, const uint8_t *magic)
{
    const uint8_t *native = !memcmp(magic+5, v1_magic+5, 5) ? v1_magic : v0_magic;
    if (magic[0] == STABLE) return sign_stable(h, page, native);
    uint32_t slot = infiltratr_load_le32(magic+1);
    if (!slot || (uint64_t)slot >= h->volume_bytes/page) return IFS_FS_CORRUPT;
    uint8_t *backup = h->allocate(h->context, page);
    uint8_t *verify = h->allocate(h->context, page);
    int rc = IFS_FS_NO_MEMORY;
    if (!backup || !verify) goto out;
    uint64_t offset = (uint64_t)slot*page;
    uint32_t at = page-SWAP_MAGIC;
    rc = ifs_fs_host_read_bytes_v2(h, offset, backup, page);
    if (rc != IFS_FS_OK) goto out;
    if (memcmp(backup+at, backup_magic, 6) ||
        infiltratr_load_le32(backup+page-4) != checksum(backup,page,slot,native)) {
        rc = IFS_FS_CORRUPT;
        goto out;
    }
    rc = write_durable(h, 0, backup, at);
    if (rc == IFS_FS_OK) rc = ifs_fs_host_read_bytes_v2(h, 0, verify, at);
    if (rc == IFS_FS_OK && memcmp(verify, backup, at)) rc = IFS_FS_IO_ERROR;
    if (rc == IFS_FS_OK) rc = sign_stable(h, page, native);
out:
    if (verify) h->release(h->context, verify);
    if (backup) h->release(h->context, backup);
    return rc;
}

int swap_recover_pending(const IfsFsMediaTargetV2 *t, uint64_t *recovered)
{
    if (!t || !ifs_fs_host_v2_valid(t->host)) return IFS_FS_INVALID;
    const IfsFsHostRuntimeV2 *h = t->host;
    if (h->capabilities & IFS_FS_HOST_READ_ONLY) return IFS_FS_ACCESS;
    if (swap_cancelled(h)) return IFS_FS_BUSY;
    /* First use the same parser as inspection. In particular a suspend image
     * takes precedence over any data bytes resembling our recovery marker. */
    SwapArea a;
    int rc = swap_open_held(t, &a, 0, 1);
    if (rc == IFS_FS_OK) { swap_close(&a); return IFS_FS_OK; }
    if (rc != IFS_FS_CORRUPT) return rc;
    for (uint32_t page=SWAP_MIN_PAGE; page <= h->volume_bytes && page <= SWAP_MAX_PAGE; page *= 2) {
        uint8_t magic[SWAP_MAGIC];
        if (t->variant && (t->variant & ~SWAP_LAYOUT_BITS) != page) continue;
        rc = ifs_fs_host_read_bytes_v2(h, page-SWAP_MAGIC, magic, sizeof(magic));
        if (rc != IFS_FS_OK) return rc;
        if (!memcmp(magic,v0_magic,SWAP_MAGIC) || !memcmp(magic,v1_magic,SWAP_MAGIC))
            return IFS_FS_CORRUPT;
        if (!swap_pending(magic)) continue;
        if (t->variant && ((t->variant & SWAP_V0) != 0) != (!memcmp(magic+5,v0_magic+5,5)))
            return IFS_FS_NOT_FOUND;
        /* A stable marker can also be a coincidental byte sequence on other
         * media. Validate the complete body against its restored native magic
         * before signing, via the parser shared with ordinary media. */
        rc = swap_validate_pending(t, page, magic);
        if (rc != IFS_FS_OK) return rc;
        rc = recover_at(h, page, magic);
        if (rc == IFS_FS_OK) *recovered = 1;
        return rc;
    }
    return IFS_FS_CORRUPT;
}

/* Select a page usable in BOTH snapshots. We never borrow a newly retired,
 * truncated or previously bad page. For v1, the union of the two bounded
 * bad-page lists cannot cover more than their combined entry count. */
static uint32_t select_slot(const SwapArea *a, const uint8_t *before, uint8_t *scratch)
{
    if (a->variant & SWAP_V0) {
        SwapArea original = *a;
        original.header = (uint8_t *)before;
        for (uint32_t n=1; n <= a->last; ++n)
            if (swap_available(&original,n) && swap_available(a,n)) return n;
        return 0;
    }
    uint32_t current_bad = swap_word(a, a->header+1032);
    uint32_t limit = a->bad_count + current_bad + 1;
    uint32_t last = swap_word(a, a->header+1028);
    if (limit > last) limit = last;
    if (limit > a->last) limit = a->last;
    memset(scratch,0,limit+1);
    for (uint32_t i=0; i < a->bad_count; ++i)
        if (a->bad[i] <= limit) scratch[a->bad[i]] = 1;
    for (uint32_t i=0; i < current_bad; ++i) {
        uint32_t n = swap_word(a,a->header+SWAP_TABLE+4*i);
        if (n <= limit) scratch[n] = 1;
    }
    for (uint32_t n=1; n <= limit; ++n) if (!scratch[n]) return n;
    return 0;
}

int swap_update(SwapArea *a, const uint8_t *before)
{
    const IfsFsHostRuntimeV2 *h = a->host;
    if (swap_cancelled(h)) return IFS_FS_BUSY;
    if (!memcmp(before,a->header,a->page)) return IFS_FS_OK;
    uint8_t *record = h->allocate(h->context,a->page);
    uint8_t *original = h->allocate(h->context,a->page);
    uint8_t *witness = h->allocate(h->context,a->page);
    int rc = IFS_FS_NO_MEMORY;
    if (!record || !original || !witness) goto out;
    uint32_t slot = select_slot(a,before,record);
    if (!slot) { rc=IFS_FS_NO_SPACE; goto out; }
    uint64_t offset = (uint64_t)slot*a->page;
    uint32_t at = a->page-SWAP_MAGIC;
    const uint8_t *native = before+at;
    uint8_t locator[4], state = STABLE;
    infiltratr_store_le32(locator,slot);
    memcpy(record,before,at);
    memcpy(record+at,backup_magic,6);
    infiltratr_store_le32(record+a->page-4,checksum(before,a->page,slot,native));
    rc = ifs_fs_host_read_bytes_v2(h,offset,original,a->page);
    if (rc != IFS_FS_OK) goto out;
    if (swap_cancelled(h)) { rc=IFS_FS_BUSY; goto out; }
    /* From this first write to the last flush cancellation is deferred. */
    rc = write_durable(h,offset,record,a->page);
    if (rc == IFS_FS_OK) rc = ifs_fs_host_read_bytes_v2(h,offset,witness,a->page);
    if (rc == IFS_FS_OK && memcmp(record,witness,a->page)) rc=IFS_FS_IO_ERROR;
    if (rc == IFS_FS_OK) rc = write_durable(h,at,&state,1);
    if (rc == IFS_FS_OK) rc = write_durable(h,at+1,locator,sizeof(locator));
    state=UNDO;
    if (rc == IFS_FS_OK) rc = write_durable(h,at,&state,1);
    if (rc == IFS_FS_OK) rc = write_durable(h,0,a->header,at);
    if (rc == IFS_FS_OK) rc = ifs_fs_host_read_bytes_v2(h,0,witness,a->page);
    if (rc == IFS_FS_OK && (memcmp(witness,a->header,at) || witness[at] != UNDO ||
        memcmp(witness+at+1,locator,4) || memcmp(witness+at+5,native+5,5))) rc=IFS_FS_IO_ERROR;
    if (rc == IFS_FS_OK) rc = sign_stable(h,a->page,native);
    if (rc == IFS_FS_OK) rc = ifs_fs_host_read_bytes_v2(h,0,witness,a->page);
    if (rc == IFS_FS_OK && memcmp(witness,a->header,a->page)) rc=IFS_FS_IO_ERROR;
    if (rc != IFS_FS_OK) {
        uint8_t magic[SWAP_MAGIC];
        /* Never release our only undo image if the state of the primary
         * header is unknown or the host remains inaccessible. */
        if (ifs_fs_host_read_bytes_v2(h,at,magic,sizeof(magic)) != IFS_FS_OK) goto out;
        if (swap_pending(magic)) {
            if (recover_at(h,a->page,magic) != IFS_FS_OK) goto out;
        } else if (memcmp(magic,native,SWAP_MAGIC)) goto out;
    }
    /* Even residual bytes in the unused scratch slot survive a normal edit.
     * After abrupt power loss only native metadata and usable capacity are
     * promised; inactive swap slots contain no allocated user objects. */
    if (write_durable(h,offset,original,a->page) != IFS_FS_OK) rc=IFS_FS_IO_ERROR;
out:
    if (witness) h->release(h->context,witness);
    if (original) h->release(h->context,original);
    if (record) h->release(h->context,record);
    return rc;
}

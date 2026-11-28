/* SPDX-License-Identifier: GPL-3.0-or-later
 * A swap area has no persistent live allocation table. The parser consumes
 * one bounded page and does not access a path, open a device or activate VM.
 */
#include "swap_internal.h"
#include <infiltratr/endian.h>
#include <infiltratr/filesystem_format_choices_v2.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t tux_on_ice[] = {0xed,0xc3,0x02,0xe9,0x98,0x56,0xe5,0x0c};
static const char current_magic[] = "SWAPSPACE2", legacy_magic[] = "SWAP-SPACE";

static int suspend_magic(const uint8_t *p)
{
    return !memcmp(p, "S1SUSPEND", 9) || !memcmp(p, "S2SUSPEND", 9) ||
           !memcmp(p, "ULSUSPEND", 9) || !memcmp(p, "LINHIB0001", 10) ||
           !memcmp(p, tux_on_ice, sizeof(tux_on_ice));
}

int swap_cancelled(const IfsFsHostRuntimeV2 *h)
{
    return h->cancelled && h->cancelled(h->context);
}

static int valid_variant(uint32_t v)
{
    uint32_t page = v & ~SWAP_LAYOUT_BITS, flags = v & SWAP_LAYOUT_BITS;
    return page >= SWAP_MIN_PAGE && page <= SWAP_MAX_PAGE && !(page & (page - 1u)) &&
           (flags == 0 || flags == SWAP_BIG || flags == SWAP_V0 ||
            flags == (SWAP_V0 | SWAP_BE32) || flags == (SWAP_V0 | SWAP_BE64) ||
            flags == (SWAP_V0 | SWAP_AMBIGUOUS));
}

uint32_t swap_word(const SwapArea *a, const uint8_t *p)
{
    return a->variant & SWAP_BIG ? infiltratr_load_be32(p) : infiltratr_load_le32(p);
}

void swap_store(const SwapArea *a, uint8_t *p, uint32_t value)
{
    if (a->variant & SWAP_BIG) infiltratr_store_be32(p, value);
    else infiltratr_store_le32(p, value);
}

static int compare_u32(const void *left, const void *right)
{
    uint32_t a = *(const uint32_t *)left, b = *(const uint32_t *)right;
    return a < b ? -1 : a > b;
}

static int parse_current(SwapArea *a)
{
    if (infiltratr_load_le32(a->header + 1024) == 1) a->variant = a->page;
    else if (infiltratr_load_be32(a->header + 1024) == 1) a->variant = SWAP_BIG | a->page;
    else return IFS_FS_CORRUPT;
    a->last = swap_word(a, a->header + 1028);
    uint32_t count = swap_word(a, a->header + 1032);
    if (!a->last || (uint64_t)a->last + 1 > a->host->volume_bytes / a->page ||
        count > (a->page - SWAP_TABLE - SWAP_MAGIC) / 4) return IFS_FS_CORRUPT;
    if (!count) return IFS_FS_OK;
    a->bad = a->host->allocate(a->host->context, (size_t)count * sizeof(*a->bad));
    if (!a->bad) return IFS_FS_NO_MEMORY;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t n = swap_word(a, a->header + SWAP_TABLE + 4u*i);
        /* A duplicate contributes no new information. An out-of-range index
         * could instead be a damaged pointer to an unknown bad page. Its
         * intended value cannot be reconstructed from this format. */
        if (!n || n > a->last) return IFS_FS_CORRUPT;
        a->bad[i] = n;
    }
    qsort(a->bad, count, sizeof(*a->bad), compare_u32);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t n = a->bad[i];
        if (a->bad_count && n == a->bad[a->bad_count-1]) ++a->errors;
        else a->bad[a->bad_count++] = n;
    }
    return a->bad_count < a->last ? IFS_FS_OK : IFS_FS_CORRUPT;
}

/* Historic Linux numbers bits in native words. Little-endian 32/64-bit
 * words give the same bytes. Big-endian words reverse the byte index within
 * each 4- or 8-byte word. Never interpret the signature as bitmap bytes. */
uint32_t swap_bitmap_limit(const SwapArea *a)
{
    return (a->page - SWAP_MAGIC) * 8u;
}

int swap_available(const SwapArea *a, uint32_t n)
{
    uint32_t byte = swap_bitmap_byte(n, a->bitmap_xor);
    return byte < a->page - SWAP_MAGIC && ((a->header[byte] >> (n % 8u)) & 1);
}

void swap_bit(SwapArea *a, uint32_t n, int usable)
{
    uint32_t byte = swap_bitmap_byte(n, a->bitmap_xor);
    uint8_t bit = (uint8_t)(1u << (n % 8u));
    if (byte >= a->page - SWAP_MAGIC) return;
    if (usable) a->header[byte] |= bit;
    else a->header[byte] &= (uint8_t)~bit;
}

static int bitmap_geometry(const SwapArea *a, uint32_t *last, uint32_t *good)
{
    *last = *good = 0;
    if (swap_available(a, 0)) return 0;
    uint64_t slots = a->host->volume_bytes / a->page;
    for (uint32_t n = 1; n < swap_bitmap_limit(a); ++n) {
        if (!swap_available(a, n)) continue;
        if (n >= slots) return 0;
        *last = n;
        ++*good;
    }
    return *good != 0;
}

static int parse_bitmap(SwapArea *a, uint32_t hint, int recognition)
{
    const uint32_t layouts[] = {SWAP_V0, SWAP_V0 | SWAP_BE32, SWAP_V0 | SWAP_BE64};
    const uint32_t masks[] = {0, 3, 7};
    uint32_t selected = 0, chosen_xor = 0;
    /* An ambiguous CORE.PROBE result is not an explicit producer hint.
     * Round-tripping that result through a generic consumer must never
     * grant permission to reinterpret foreign bits in a guessed order. */
    if (hint & SWAP_AMBIGUOUS) hint = 0;
    for (unsigned i = 0; i < 3; ++i) {
        uint32_t good, last, variant = layouts[i] | a->page;
        if (hint && variant != hint) continue;
        a->bitmap_xor = masks[i];
        if (!bitmap_geometry(a, &last, &good)) continue;
        if (selected) {
            /* No producer field distinguishes these interpretations. A caller
             * may use its known producer as a hint. Recognition alone never
             * grants authority to interpret or mutate an ambiguous bitmap. */
            if (!recognition) return IFS_FS_UNSUPPORTED;
            a->variant = SWAP_V0 | SWAP_AMBIGUOUS | a->page;
            return IFS_FS_OK;
        }
        selected = variant;
        chosen_xor = masks[i];
        a->last = last;
        a->bad_count = last - good;
    }
    if (!selected) return IFS_FS_CORRUPT;
    a->bitmap_xor = chosen_xor;
    a->variant = selected;
    return IFS_FS_OK;
}

/* Validate the stable primary body or the undo body using exactly the same
 * parser as ordinary media. No caller receives a private recovery interface. */
int swap_validate_pending(const IfsFsMediaTargetV2 *t, uint32_t page, const uint8_t *magic)
{
    SwapArea a = {.host=t->host, .page=page};
    uint64_t offset = 0;
    if (magic[0] == 't') {
        uint32_t slot = infiltratr_load_le32(magic+1);
        if (!slot || slot >= t->host->volume_bytes / page) return IFS_FS_CORRUPT;
        offset = (uint64_t)slot * page;
    }
    a.header = a.host->allocate(a.host->context, page);
    if (!a.header) return IFS_FS_NO_MEMORY;
    int rc = ifs_fs_host_read_bytes_v2(a.host, offset, a.header, page);
    if (rc == IFS_FS_OK) {
        if (!memcmp(magic+5, current_magic+5, 5)) {
            rc = parse_current(&a);
            if (rc == IFS_FS_OK && t->variant && t->variant != page && t->variant != a.variant)
                rc = IFS_FS_NOT_FOUND;
        } else rc = parse_bitmap(&a, t->variant, 0);
    }
    swap_close(&a);
    return rc;
}

void swap_close(SwapArea *a)
{
    if (a->bad) a->host->release(a->host->context, a->bad);
    if (a->header) a->host->release(a->host->context, a->header);
    a->bad = NULL;
    a->header = NULL;
    swap_leave(&a->lease);
}

static int load_area(const IfsFsMediaTargetV2 *t, SwapArea *a, int writable,
                     int repairable, int recognition, int acquire)
{
    memset(a, 0, sizeof(*a));
    if (!t || !ifs_fs_host_v2_valid(t->host)) return IFS_FS_INVALID;
    a->host = t->host;
    if (t->variant && !valid_variant(t->variant)) return IFS_FS_UNSUPPORTED;
    if (writable && (a->host->capabilities & IFS_FS_HOST_READ_ONLY)) return IFS_FS_ACCESS;
    if (swap_cancelled(a->host)) return IFS_FS_BUSY;
    uint32_t maximum = t->variant ? t->variant & ~SWAP_LAYOUT_BITS : SWAP_MAX_PAGE;
    while (maximum > a->host->volume_bytes) maximum /= 2;
    if (maximum < SWAP_MIN_PAGE) return IFS_FS_NOT_FOUND;
    if (acquire) {
        int locked = swap_enter(&a->lease, a->host, writable);
        if (locked != IFS_FS_OK) return locked;
    }
    a->header = a->host->allocate(a->host->context, maximum);
    if (!a->header) { swap_close(a); return IFS_FS_NO_MEMORY; }
    uint32_t loaded = 0;
    int rc = IFS_FS_NOT_FOUND;
    for (a->page = SWAP_MIN_PAGE; a->page <= maximum; a->page *= 2) {
        if (swap_cancelled(a->host)) { rc = IFS_FS_BUSY; break; }
        rc = ifs_fs_host_read_bytes_v2(a->host, loaded, a->header + loaded, a->page - loaded);
        if (rc != IFS_FS_OK) break;
        loaded = a->page;
        const uint8_t *magic = a->header + loaded - SWAP_MAGIC;
        if (!memcmp(a->header, tux_on_ice, sizeof(tux_on_ice)) || suspend_magic(magic)) {
            rc = IFS_FS_UNSUPPORTED;
            break;
        }
        rc = IFS_FS_NOT_FOUND;
        if (t->variant && (t->variant & ~SWAP_LAYOUT_BITS) != a->page) continue;
        if (swap_pending(magic)) { rc = IFS_FS_CORRUPT; break; }
        if (!memcmp(magic, current_magic, SWAP_MAGIC)) {
            if (t->variant & SWAP_V0) break;
            rc = parse_current(a);
        }
        else if (!memcmp(magic, legacy_magic, SWAP_MAGIC)) {
            if (t->variant && !(t->variant & SWAP_V0)) break;
            rc = parse_bitmap(a, t->variant, recognition);
        } else continue;
        if (rc == IFS_FS_OK && t->variant && !(t->variant & SWAP_AMBIGUOUS) &&
            t->variant != a->variant &&
            /* The original probe reports page size for either v1 byte order. */
            !(a->variant == (t->variant | SWAP_BIG) && t->variant == a->page))
            rc = IFS_FS_NOT_FOUND;
        if (rc == IFS_FS_OK && a->errors && !repairable) rc = IFS_FS_CORRUPT;
        break;
    }
    if (rc != IFS_FS_OK) swap_close(a);
    return rc;
}

int swap_open(const IfsFsMediaTargetV2 *t, SwapArea *a, int writable, int repairable)
{
    return load_area(t, a, writable, repairable, 0, 1);
}

/* Repair holds a single writer record across recovery, reread and update. */
int swap_open_held(const IfsFsMediaTargetV2 *t, SwapArea *a, int writable, int repairable)
{
    return load_area(t, a, writable, repairable, 0, 0);
}

int swap_probe(const IfsFsHostRuntimeV2 *host, uint32_t *variant)
{
    SwapArea a;
    if (!variant) return IFS_FS_INVALID;
    *variant = 0;
    int rc = load_area(&(IfsFsMediaTargetV2){host, 0}, &a, 0, 0, 1, 1);
    if (rc == IFS_FS_OK) {
        *variant = a.variant & ~SWAP_BIG;
        swap_close(&a);
    }
    return rc;
}

/* Invalidate old identities before destructive format. A large-page old
 * signature may sit outside the new header. Finish all preflight work first. */
static int format_excludes(const SwapArea *a, uint32_t slot)
{
    if (!slot) return 0;
    if (a->variant & SWAP_V0) return !swap_available(a, slot);
    for (uint32_t i = 0; i < a->bad_count; ++i)
        if (swap_word(a, a->header + SWAP_TABLE + 4u * i) == slot) return 1;
    return 0;
}

static int withdraw(const SwapArea *a, int screened)
{
    const IfsFsHostRuntimeV2 *h = a->host;
    const uint8_t blank[SWAP_MAGIC] = {0};
    uint32_t signatures[5], count = 0;
    for (uint32_t page = SWAP_MIN_PAGE; page <= SWAP_MAX_PAGE && page <= h->volume_bytes; page *= 2) {
        uint8_t magic[SWAP_MAGIC];
        int rc = ifs_fs_host_read_bytes_v2(h, page - SWAP_MAGIC, magic, sizeof(magic));
        /* Probe stops at the first native signature. A confirmed unusable
         * data page beyond the new header may be unreadable at a larger
         * candidate signature, but cannot hide the new primary identity. */
        if (rc == IFS_FS_IO_ERROR && screened && page > a->page &&
            format_excludes(a, (page - 1u) / a->page)) continue;
        if (rc != IFS_FS_OK) return rc;
        if (!memcmp(magic, current_magic, SWAP_MAGIC) || !memcmp(magic, legacy_magic, SWAP_MAGIC) ||
            suspend_magic(magic) || swap_pending(magic)) signatures[count++] = page - SWAP_MAGIC;
    }
    if (swap_cancelled(h)) return IFS_FS_BUSY;
    for (uint32_t i = 0; i < count; ++i) {
        int rc = ifs_fs_host_write_bytes_v2(h, signatures[i], blank, sizeof(blank));
        if (rc != IFS_FS_OK) return rc;
    }
    return h->flush(h->context) ? IFS_FS_IO_ERROR : IFS_FS_OK;
}

/* Complete the optional read scan before the first destructive write. A
 * retry separates intermittent read failures from reproducible bad pages.
 * The bounded header is the only defect list retained, even on a multi-TiB
 * partition. The header page itself must always be readable. */
static int screen_pages(SwapArea *a, uint64_t slots, uint8_t *buffer)
{
    uint64_t usable = 0;
    for (uint64_t n = 0; n < slots; ++n) {
        if (swap_cancelled(a->host)) return IFS_FS_BUSY;
        int rc = ifs_fs_host_read_bytes_v2(a->host, n * a->page, buffer, a->page);
        if (rc == IFS_FS_IO_ERROR) {
            if (swap_cancelled(a->host)) return IFS_FS_BUSY;
            rc = ifs_fs_host_read_bytes_v2(a->host, n * a->page, buffer, a->page);
        }
        if (rc == IFS_FS_OK) {
            if (n && (!(a->variant & SWAP_V0) || swap_available(a, (uint32_t)n))) ++usable;
            continue;
        }
        if (rc != IFS_FS_IO_ERROR || !n) return rc;
        if (a->variant & SWAP_V0) {
            /* A v0 bitmap encodes length by its highest usable page. */
            if (n + 1 == slots) return IFS_FS_NO_SPACE;
            swap_bit(a, (uint32_t)n, 0);
        } else {
            if (a->bad_count >= (a->page - SWAP_TABLE - SWAP_MAGIC) / 4u)
                return IFS_FS_NO_SPACE;
            swap_store(a, a->header + SWAP_TABLE + 4u * a->bad_count++, (uint32_t)n);
        }
    }
    if (!(a->variant & SWAP_V0)) swap_store(a, a->header + 1032, a->bad_count);
    return usable ? IFS_FS_OK : IFS_FS_NO_SPACE;
}

static int write_flush(const IfsFsHostRuntimeV2 *h, uint32_t at, const uint8_t *p, uint32_t bytes)
{
    int rc = ifs_fs_host_write_bytes_v2(h, at, p, bytes);
    if (rc != IFS_FS_OK) return rc;
    return h->flush(h->context) ? IFS_FS_IO_ERROR : IFS_FS_OK;
}

/* Destructive format publishes a native signature only after verifying the
 * complete unsigned header. In-place maintenance uses the undo protocol. */
static int publish(SwapArea *a, const uint8_t *page, uint8_t *witness)
{
    const IfsFsHostRuntimeV2 *h = a->host;
    const uint32_t signature_at = a->page - SWAP_MAGIC;
    const uint8_t zero[SWAP_MAGIC] = {0};
    int rc = write_flush(h, signature_at, zero, SWAP_MAGIC);
    if (rc == IFS_FS_OK) rc = write_flush(h, 0, page, signature_at);
    if (rc == IFS_FS_OK) {
        rc = ifs_fs_host_read_bytes_v2(h, 0, witness, a->page);
        if (rc == IFS_FS_OK && (memcmp(witness, page, signature_at) ||
            memcmp(witness + signature_at, zero, SWAP_MAGIC))) rc = IFS_FS_IO_ERROR;
    }
    if (rc == IFS_FS_OK) rc = write_flush(h, signature_at, page + signature_at, SWAP_MAGIC);
    if (rc == IFS_FS_OK) {
        rc = ifs_fs_host_read_bytes_v2(h, 0, witness, a->page);
        if (rc == IFS_FS_OK && memcmp(witness, page, a->page)) rc = IFS_FS_IO_ERROR;
    }
    return rc;
}

static int format_held(const IfsFsHostRuntimeV2 *h, uint32_t variant, const char *label, uint32_t flags)
{
    if (!ifs_fs_host_v2_valid(h) || !label) return IFS_FS_INVALID;
    if (!valid_variant(variant) || (variant & SWAP_AMBIGUOUS) ||
        (flags & ~IFS_FS_FORMAT_SCAN_BAD_UNITS)) return IFS_FS_UNSUPPORTED;
    if (h->capabilities & IFS_FS_HOST_READ_ONLY) return IFS_FS_ACCESS;
    if (swap_cancelled(h)) return IFS_FS_BUSY;
    SwapArea a = {.host=h, .variant=variant, .page=variant & ~SWAP_LAYOUT_BITS};
    uint64_t slots = h->volume_bytes / a.page;
    if (slots < 2 || slots-1 > UINT32_MAX) return IFS_FS_UNSUPPORTED;
    size_t len = 0;
    while (len <= SWAP_LABEL_BYTES && label[len]) ++len;
    if (len > SWAP_LABEL_BYTES) return IFS_FS_INVALID;
    if ((variant & SWAP_V0) && (len || slots > swap_bitmap_limit(&a))) return IFS_FS_UNSUPPORTED;
    a.header = h->allocate(h->context, a.page);
    if (!a.header) return IFS_FS_NO_MEMORY;
    memset(a.header, 0, a.page);
    int rc = IFS_FS_OK;
    if (variant & SWAP_V0) {
        a.bitmap_xor = variant & SWAP_BE64 ? 7 : variant & SWAP_BE32 ? 3 : 0;
        for (uint32_t n=1; n < slots; ++n) swap_bit(&a, n, 1);
        /* The v0 length is inferred from the highest set bit. On a
         * big-endian partial final word some bits coincide with the
         * signature. Never publish a shorter layout as the requested one. */
        if (!swap_available(&a, (uint32_t)(slots-1))) {
            rc = IFS_FS_UNSUPPORTED;
            goto done;
        }
        memcpy(a.header + a.page - SWAP_MAGIC, legacy_magic, SWAP_MAGIC);
    } else {
        /* Modern Linux reserves the first KiB for disklabels/boot loaders.
         * Leave it intact except when explicitly reformatting a resume image. */
        rc = ifs_fs_host_read_bytes_v2(h, 0, a.header, 1024);
        if (rc != IFS_FS_OK) goto done;
        if (!memcmp(a.header, tux_on_ice, sizeof(tux_on_ice))) memset(a.header, 0, sizeof(tux_on_ice));
        swap_store(&a, a.header + 1024, 1);
        swap_store(&a, a.header + 1028, (uint32_t)(slots-1));
        rc = ifs_fs_host_random_bytes_v2(h, a.header + SWAP_UUID, 16);
        if (rc != IFS_FS_OK) goto done;
        a.header[1042] = (a.header[1042] & 15u) | 64u;
        a.header[1044] = (a.header[1044] & 63u) | 128u;
        memcpy(a.header + SWAP_LABEL, label, len);
        memcpy(a.header + a.page - SWAP_MAGIC, current_magic, SWAP_MAGIC);
    }
    uint8_t *witness = h->allocate(h->context, a.page);
    if (!witness) { rc = IFS_FS_NO_MEMORY; goto done; }
    if (flags & IFS_FS_FORMAT_SCAN_BAD_UNITS) rc = screen_pages(&a, slots, witness);
    if (rc == IFS_FS_OK) rc = withdraw(&a, (flags & IFS_FS_FORMAT_SCAN_BAD_UNITS) != 0);
    if (rc == IFS_FS_OK) rc = publish(&a, a.header, witness);
    h->release(h->context, witness);
done:
    swap_close(&a);
    return rc;
}


int swap_format(const IfsFsHostRuntimeV2 *h, uint32_t variant, const char *label, uint32_t flags)
{
    SwapLease lease = {0};
    int rc = swap_enter(&lease, h, 1);
    if (rc != IFS_FS_OK) return rc;
    rc = format_held(h, variant, label, flags);
    swap_leave(&lease);
    return rc;
}

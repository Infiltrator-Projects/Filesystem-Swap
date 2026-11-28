/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef INFILTRATOR_SWAP_INTERNAL_H
#define INFILTRATOR_SWAP_INTERNAL_H
#include <infiltratr/filesystem_media_v2.h>
#include <stdint.h>

enum { SWAP_MIN_PAGE = 4096, SWAP_MAX_PAGE = 65536, SWAP_MAGIC = 10,
       SWAP_TABLE = 1536, SWAP_UUID = 1036, SWAP_LABEL = 1052, SWAP_LABEL_BYTES = 16 };
#define SWAP_V0 UINT32_C(0x80000000)
#define SWAP_BE32 UINT32_C(0x40000000)
#define SWAP_BE64 UINT32_C(0x20000000)
#define SWAP_BIG UINT32_C(0x10000000)
#define SWAP_AMBIGUOUS UINT32_C(0x08000000)
#define SWAP_LAYOUT_BITS (SWAP_V0 | SWAP_BE32 | SWAP_BE64 | SWAP_BIG | SWAP_AMBIGUOUS)

/* Header bytes are preserved verbatim. The sorted index is a separate view:
 * foreign bad-page tables need not be ordered and reads never rewrite them. */
/* The host's stable context identifies a binding during its lifetime. Each
 * call owns a stack record, so independent volumes have no session limit. */
typedef struct SwapLease {
    const void *key;
    int writing, registered;
    struct SwapLease *next;
} SwapLease;

int swap_enter(SwapLease *, const IfsFsHostRuntimeV2 *, int writing);
void swap_leave(SwapLease *);

typedef struct {
    SwapLease lease;
    const IfsFsHostRuntimeV2 *host;
    uint8_t *header;
    uint32_t page, variant, last, bad_count, *bad;
    uint32_t bitmap_xor, errors;
} SwapArea;

int swap_open(const IfsFsMediaTargetV2 *, SwapArea *, int writable, int repairable);
int swap_open_held(const IfsFsMediaTargetV2 *, SwapArea *, int writable, int repairable);
void swap_close(SwapArea *);
int swap_probe(const IfsFsHostRuntimeV2 *, uint32_t *);
int swap_format(const IfsFsHostRuntimeV2 *, uint32_t, const char *, uint32_t);
int swap_inspect(const IfsFsMediaTargetV2 *, IfsFsMediaInfoV2 *);
int swap_map(const IfsFsMediaTargetV2 *, uint64_t, IfsFsAllocationRangeV2 *, uint32_t, uint32_t *);
int swap_uuid(const IfsFsMediaTargetV2 *, const uint8_t uuid[16]);
int swap_label(const IfsFsMediaTargetV2 *, const uint8_t *, uint32_t);
int swap_resize(const IfsFsMediaTargetV2 *, uint64_t);
int swap_check(const IfsFsMediaTargetV2 *, uint64_t *);
int swap_repair(const IfsFsMediaTargetV2 *, uint64_t *);
int swap_retire(const IfsFsMediaTargetV2 *, uint64_t, uint64_t);
int swap_trim(const IfsFsMediaTargetV2 *, uint64_t, uint64_t);
int swap_cancelled(const IfsFsHostRuntimeV2 *);
uint32_t swap_word(const SwapArea *, const uint8_t *);
int swap_validate_pending(const IfsFsMediaTargetV2 *, uint32_t, const uint8_t *);
int swap_pending(const uint8_t *);
int swap_recover_pending(const IfsFsMediaTargetV2 *, uint64_t *);
void swap_store(const SwapArea *, uint8_t *, uint32_t);
static inline uint32_t swap_bitmap_byte(uint32_t slot, uint32_t byte_xor)
{
    return (slot / 8u) ^ byte_xor;
}
int swap_available(const SwapArea *, uint32_t);
void swap_bit(SwapArea *, uint32_t, int);
uint32_t swap_bitmap_limit(const SwapArea *);
int swap_update(SwapArea *, const uint8_t *);
#endif

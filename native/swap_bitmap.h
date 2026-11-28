/* SPDX-License-Identifier: GPL-3.0-or-later
 * The historic Linux v0 header is a bitmap of usable page numbers. The final
 * ten bytes hold the signature and are never bitmap data. A cleared interior
 * bit records an unavailable slot. Trailing cleared bits do not establish a
 * filesystem length beyond the highest positively identified usable slot.
 */
#ifndef INFS_SWAP_BITMAP_H
#define INFS_SWAP_BITMAP_H
#include <stdint.h>
#define IFS_SWAP_LEGACY_VARIANT UINT32_C(0x80000000)

static inline int swap_bitmap_page_available(const uint8_t *header, uint32_t page)
{
    return (header[page / 8u] >> (page % 8u)) & 1u;
}

static inline int swap_bitmap_summary(const uint8_t *header, uint32_t page_size,
                                      uint64_t media_bytes, uint32_t *last,
                                      uint32_t *usable)
{
    uint32_t highest = 0, count = 0;
    if (page_size < 10 || page_size > 65536 || (header[0] & 1u)) return 0;
    const uint32_t limit = (page_size - 10u) * 8u;
    const uint64_t complete_pages = media_bytes / page_size;
    for (uint32_t page = 1; page < limit; ++page) {
        if (!swap_bitmap_page_available(header, page)) continue;
        if (page >= complete_pages) return 0;
        highest = page;
        ++count;
    }
    if (!count) return 0;
    *last = highest;
    *usable = count;
    return 1;
}
#endif

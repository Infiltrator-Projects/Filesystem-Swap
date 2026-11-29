# Linux swap technical reference

> **Current repository boundary — Linux swap version 1 (`SWAPSPACE2`).** This is the intended independent v1 paging-area provider, with supported byte orders and page sizes retained as native modes. Historical v0 bitmap media (`SWAP-SPACE`) now belong to [Filesystem-Swap0](https://github.com/Infiltrator-Projects/Filesystem-Swap0). The existing code, tests, packages and published documentation still describe or implement the combined v0/v1 engine with legacy `swap` / `SWAP.so` identity; source, fixture ownership, packaging and provider identity separation are pending. Previous combined-provider qualification does not certify the separated build. No ordinary file namespace or BOOT reader is applicable.

## 1. Paging areas and ownership

Linux uses a swap partition or a sequence of disk extents belonging to a swap file as backing storage for memory pages. The area has one header at offset zero. The kernel tracks live slot references in memory. Paths, directories, file permissions and file extents belong to the outer filesystem when the area is a file. BOOT requires a file namespace and therefore skips this hosted provider.

Virtual-memory paging predates Linux. Historical Linux swap areas used a bitmap of usable pages. Later kernels introduced a versioned header with a last-page field and a bad-page list. Hibernation temporarily gives the medium another identity so the operating system can locate its saved memory image.

## 2. Geometry and recognition

Probe considers page sizes of 4, 8, 16, 32 and 64 KiB that fit the partition. A ten-byte signature ends the first page. For 4 KiB pages it starts at 4086. For 64 KiB it starts at 65526. The host sector size governs I/O alignment. The swap page size governs slot addressing. Slot n begins at n times the page size.

SWAPSPACE2 introduces the v1 header. SWAP-SPACE introduces the historical v0 bitmap. Resume signatures S1SUSPEND, S2SUSPEND, ULSUSPEND, LINHIB0001 and the TuxOnIce marker exclude ordinary inspection and maintenance. A destructive format is a separate, explicit operation. The formatter counts complete pages and preserves any trailing partial page.

## 3. Version 1 header

Bytes 0 through 1023 are reserved for loaders and disklabels. Formatting preserves these bytes except for a TuxOnIce marker explicitly displaced by reformatting. The version at 1024, inclusive last page at 1028 and bad-page count at 1032 are 32-bit integers in the producer's byte order. Read the value 1 in either order to select the decoder.

The raw 16-byte UUID begins at 1036. The 16-byte label begins at 1052. A zero byte ends a shorter label. The reserved area extends from 1068 through 1535. Bad page numbers begin at 1536, each four bytes. Their count cannot exceed the whole entries between 1536 and the signature. Every number must lie between one and the last page. Independent writers may use any order. At least one usable data page must remain.

Formatting requests 16 bytes of host entropy and sets the UUID version and variant bits. Offline maintenance accepts a replacement UUID, sixteen zeros to clear it, or a label of up to 16 non-NUL bytes. Byte order applies only to integers. All unspecified header bytes survive a metadata edit.

## 4. Capacity and physical allocation

For 256 MiB and 4096-byte pages there are 65536 slots. Slot zero contains the header. With no bad pages, 65535 slots supply 268431360 bytes. Marking slots 7 and 500 bad leaves 65533 usable slots. Slot 500 begins at byte 2048000. The inclusive v1 last-page field accommodates up to 2^32 complete slots. Kernel activation limits can be lower.

The physical map marks the header, bad pages and space beyond the declared area reserved. An exclusive inactive binding reports usable slots free. A shared reader reports their live status unknown. Defragmenter consumes these byte ranges through Common V2. A raw swap area contains no files for relocation. Relocating a swap file's outer extents requires deactivation and the outer filesystem's own relocation operation.

## 5. Historical bitmap layouts

For slot n, begin at byte n / 8 and select bit n modulo 8. On little-endian producers the byte address is unchanged. For big-endian 32-bit words XOR the byte address with 3. For big-endian 64-bit words XOR it with 7. Exclude the ten signature bytes and all slots beyond the container. Bit zero must be clear. A set bit makes the slot usable. The highest usable slot bounds the managed area.

Some bitmaps satisfy more than one word layout. Recognition returns the page size with the v0 and ambiguity bits set. Inspection or mutation then needs the known producer layout. Generic software must preserve this ambiguity. For example, physical byte zero, bit one denotes slot 1 for little-endian words, slot 25 for big-endian 32-bit words and slot 57 for big-endian 64-bit words.

The legacy layout has no independent length, UUID or label. Resizing rejects a final slot that the bitmap cannot mark usable. Retiring the highest usable slot lowers the inferred end. An interior clear bit remains unavailable across an ordinary resize.

## 6. Formatting and media maintenance

Common V2 enumerates 25 format choices. Each of the five page sizes supports v1 in both byte orders and v0 in all three word layouts. The default is v1 little-endian with 4 KiB pages. The format catalogue supplies each input variant, expected probe results, geometry, label support and optional read-screening flag. Files reads these choices from the installed module.

A writable host must hold an exclusive inactive lease and provide a durable flush. Optional screening reads complete candidate pages and retries an I/O failure before recording a defective slot in the native table or bitmap. Failure in the header, an exhausted table or loss of the last usable slot stops publication. The formatter withdraws prior identities, writes and verifies the unsigned header, then publishes and verifies the native signature.

Label changes, UUID changes, resize, repair and retirement use the recovery protocol on the following page. Trim accepts only an aligned range entirely within an available run on an exclusive host with discard support. It preserves the header, retired slots and partition tail. The host kernel controls activation, priority, discard policy during paging and live memory ownership.

## 7. Header edits and recovery

An offline edit first validates the original header. It borrows a data slot usable in both the old and new layouts and saves the original header body there. The backup trailer carries SUndo1 and a CRC32 covering the page size, slot, native signature and body. The provider flushes and reads back the backup before changing the signature.

A lowercase r at the start of the signature marks a complete primary body. While in that state the provider writes the four-byte little-endian undo slot locator. It flushes a change to t before replacing the primary body. The final five native signature bytes identify the original revision throughout. After validating the complete edited body, it returns to r, restores the native signature and flushes. A successful edit also restores the borrowed slot's previous contents.

After interruption, explicit repair validates the remaining evidence. State r republishes a structurally valid primary body. State t requires a valid undo slot and checksum before restoration. An unrecognisable body or mismatched checksum stops recovery. Duplicate v1 bad-page entries can be removed without losing defect information. An out-of-range entry has no uniquely recoverable value. A second writer to the same host binding receives BUSY.

## 8. Source and qualification

The canonical export is infiltrator_filesystem_api_v2. CORE provides recognition, VOLUME provides formatting and offline media operations, and FORMAT_PROFILE provides default and enumerated layouts. A separate operating-system view can read aggregate active usage from the host. On-disk inspection always uses the provider.

Historical qualification includes an amd64 Debian Etch mkswap bitmap. The current programming changes await organisation-wide testing, which includes foreign media, interrupted writes, rollback, bad reads, both producer byte orders, host sector sizes and native package integration. A source revision records precisely what was implemented.

Linux swap header declarations are in include/linux/swap.h and activation rules in mm/swapfile.c. Util-linux supplies independent mkswap and swaplabel implementations. The project's canonical Common V2 specification is in Libraries.

[Linux v6.12 swap header](https://github.com/torvalds/linux/blob/v6.12/include/linux/swap.h) · [Linux v6.12 swap activation](https://github.com/torvalds/linux/blob/v6.12/mm/swapfile.c) · [util-linux](https://github.com/util-linux/util-linux) · [Common V2](https://github.com/Infiltrator-Projects/Libraries/blob/main/docs/FILESYSTEM_COMMON_ABI_V2.md)

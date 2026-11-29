# Filesystem-Swap1

> **Current repository boundary — Linux swap version 1 (`SWAPSPACE2`).** This is the intended independent v1 paging-area provider, with supported byte orders and page sizes retained as native modes. Historical v0 bitmap media (`SWAP-SPACE`) now belong to [Filesystem-Swap0](https://github.com/Infiltrator-Projects/Filesystem-Swap0). The existing code, tests, packages and published documentation still describe or implement the combined v0/v1 engine with legacy `swap` / `SWAP.so` identity; source, fixture ownership, packaging and provider identity separation are pending. Previous combined-provider qualification does not certify the separated build. No ordinary file namespace or BOOT reader is applicable.

`SWAP.so` provides native Linux paging-area operations on devices and images through the hosted Common V2 interface. It supports v1 SWAPSPACE2 in both byte orders and historical v0 SWAP-SPACE in little-endian, big-endian 32-bit and big-endian 64-bit bitmap layouts. Each supports 4, 8, 16, 32 and 64 KiB pages.

The provider recognises and formats media, inspects geometry and identity, maps physical space, grows and shrinks the managed area, retires unusable pages, checks and repairs recoverable damage, and trims an eligible inactive range. Version 1 also supports UUID and label updates. Formatting can screen for read defects before publishing a new header. Mutation requires exclusive inactive media and a durable host. Shared readers see live slot usage as unknown.

The single public entry point is `infiltrator_filesystem_api_v2`. Files discovers the formatter choices, and Defragmenter can display the physical allocation map. Linux manages active virtual-memory pages. BOOT skips this hosted paging provider because the format has no directories or ordinary files.

## Installation and source

CMake installs the shared object at `/System/Filesystems/SWAP.so` and the illustrated technical manual at `/System/Resources/Documentation/Filesystem-Swap.pdf`. The repository contains the portable amd64 DEB and native RUN build paths. Qualification and release of the new implementation are pending the organisation-wide testing pass.

[Technical manual](docs/Swap.pdf) · [Editable reference](docs/Swap-TECHNICAL-REFERENCE.md) · [Provider source](module/swap_module.c) · [Migration record](MIGRATION_STATUS.md) · [Historical qualification](https://github.com/Infiltrator-Projects/Filesystem-Swap/actions/runs/45520126664)

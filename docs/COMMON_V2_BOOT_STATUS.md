# Swap and BOOT

> **Current repository boundary — Linux swap version 1 (`SWAPSPACE2`).** This is the intended independent v1 paging-area provider, with supported byte orders and page sizes retained as native modes. Historical v0 bitmap media (`SWAP-SPACE`) now belong to [Filesystem-Swap0](https://github.com/Infiltrator-Projects/Filesystem-Swap0). The existing code, tests, packages and published documentation still describe or implement the combined v0/v1 engine with legacy `swap` / `SWAP.so` identity; source, fixture ownership, packaging and provider identity separation are pending. Previous combined-provider qualification does not certify the separated build. No ordinary file namespace or BOOT reader is applicable.

The independent provider runs in the hosted Common V2 profile. Its core probes paging areas and its volume and format-profile groups expose offline media operations. Swap contains no directory tree, kernel path or initramfs path. BOOT's ordinary profile and group negotiation therefore excludes it.

The build installs one hosted shared object. A format request uses the authenticated host's partition geometry, exclusive lease and entropy source. A v0 bitmap can require an explicit producer hint, and a resume image requires the operating system's hibernation protocol.

[Provider profile and group descriptor](../module/swap_module.c) · [Technical manual](Swap.pdf)

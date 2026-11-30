# Filesystem-Swap1

## Mandatory original operating-system compatibility

**Modern implementation; original filesystem behaviour; complete native compatibility.** This is a binding engineering requirement for this provider, not a claim that qualification is already complete.

- The authoritative target is the original on-disk format and the original operating system(s) for each supported historical version and variant. Use original specifications, manuals, reference implementations and observed original-system behaviour; a modern driver or utility is an independent oracle, not a substitute for the original system.
- Media created or modified by the Common V2 provider must be recognised and usable by the original system, and original-system media must be usable by the provider. Verify bidirectional creation, reading, writing, modification, remounting and native checking/repair wherever applicable. For non-file formats, apply the equivalent native lifecycle and semantics.
- Preserve native signatures, structures, allocation rules, metadata, names, limits, feature flags, ordering, recovery semantics and variant boundaries. Implement every applicable original feature; do not invent unsupported features or silently substitute another format. Default to the original-compatible profile; later legitimate native variants must be explicitly selected where necessary.
- Better algorithms, caching, memory management, indexing, allocation and defragmentation are encouraged only when their externally observable behaviour and resulting media remain fully compatible. No private on-disk journals, reserved-field markers, proprietary extensions or modernised format semantics. Do not consume reserved space contrary to original rules.
- The production implementation remains the canonical Common V2 shared object; no kernel VFS/FUSE, external formatter or alternate production engine may substitute for it. External implementations may be used as independent test oracles only.
- Qualification must include original-system interoperability on genuine hardware or an authentic original OS running in emulation/virtualisation, including both media origins, native limits and variants, and applicable native recovery/maintenance. Record OS/version, geometry, exact source revision, operations, evidence and limitations. Modern-tool exchange, internal tests, packaging, and publication are separate evidence; none alone establishes original-system parity. Never weaken tests or report unsupported operations as successful.
- Treat any discovered incompatibility as a defect, even after a stable release. Keep implementation completion, original-system interoperability and release status distinct; explicitly record unverified scope and do not claim full compatibility before it is demonstrated.


> **Current repository boundary — Linux swap version 1 (`SWAPSPACE2`).** This is the intended independent v1 paging-area provider, with supported byte orders and page sizes retained as native modes. Historical v0 bitmap media (`SWAP-SPACE`) now belong to [Filesystem-Swap0](https://github.com/Infiltrator-Projects/Filesystem-Swap0). The existing code, tests, packages and published documentation still describe or implement the combined v0/v1 engine with legacy `swap` / `SWAP.so` identity; source, fixture ownership, packaging and provider identity separation are pending. Previous combined-provider qualification does not certify the separated build. No ordinary file namespace or BOOT reader is applicable.

`SWAP.so` provides native Linux paging-area operations on devices and images through the hosted Common V2 interface. It supports v1 SWAPSPACE2 in both byte orders and historical v0 SWAP-SPACE in little-endian, big-endian 32-bit and big-endian 64-bit bitmap layouts. Each supports 4, 8, 16, 32 and 64 KiB pages.

The provider recognises and formats media, inspects geometry and identity, maps physical space, grows and shrinks the managed area, retires unusable pages, checks and repairs recoverable damage, and trims an eligible inactive range. Version 1 also supports UUID and label updates. Formatting can screen for read defects before publishing a new header. Mutation requires exclusive inactive media and a durable host. Shared readers see live slot usage as unknown.

The single public entry point is `infiltrator_filesystem_api_v2`. Files discovers the formatter choices, and Defragmenter can display the physical allocation map. Linux manages active virtual-memory pages. BOOT skips this hosted paging provider because the format has no directories or ordinary files.

## Installation and source

CMake installs the shared object at `/System/Filesystems/SWAP.so` and the illustrated technical manual at `/System/Resources/Documentation/Filesystem-Swap.pdf`. The repository contains the portable amd64 DEB and native RUN build paths. Qualification and release of the new implementation are pending the organisation-wide testing pass.

[Technical manual](docs/Swap.pdf) · [Editable reference](docs/Swap-TECHNICAL-REFERENCE.md) · [Provider source](module/swap_module.c) · [Migration record](MIGRATION_STATUS.md) · [Historical qualification](https://github.com/Infiltrator-Projects/Filesystem-Swap/actions/runs/45520126664)

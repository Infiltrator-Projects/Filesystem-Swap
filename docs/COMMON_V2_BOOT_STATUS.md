# Swap and BOOT

The independent provider runs in the hosted Common V2 profile. Its core probes paging areas and its volume and format-profile groups expose offline media operations. Swap contains no directory tree, kernel path or initramfs path. BOOT's ordinary profile and group negotiation therefore excludes it.

The build installs one hosted shared object. A format request uses the authenticated host's partition geometry, exclusive lease and entropy source. A v0 bitmap can require an explicit producer hint, and a resume image requires the operating system's hibernation protocol.

[Provider profile and group descriptor](../module/swap_module.c) · [Technical manual](Swap.pdf)

/* SPDX-License-Identifier: GPL-3.0-or-later
 * A hosted paging area exposes offline storage operations through Common V2.
 * Its descriptor lets both legacy-length and media-aware V2 clients negotiate
 * the same VOLUME group without manufacturing a mounted directory namespace.
 */
#include "swap_internal.h"

static const IfsFsCoreOpsV2 core = {
    .header = {IFS_FS_GROUP_ABI_V2, sizeof(IfsFsCoreOpsV2),
               IFS_FS_GROUP_CORE, 0u, IFS_FS_CORE_PROBE},
    .probe = swap_probe
};
static const IfsFsVolumeIdentityOpsV2 volume = {
    .media = {
        .volume = {
            .header = {IFS_FS_GROUP_ABI_V2, sizeof(IfsFsVolumeIdentityOpsV2),
                       IFS_FS_GROUP_VOLUME, 0u, IFS_FS_VOLUME_FORMAT},
            .format = swap_format
        },
        .media_abi = IFS_FS_GROUP_ABI_V2,
        .media_capabilities = IFS_FS_MEDIA_ALL,
        .inspect = swap_inspect, .map = swap_map, .set_label = swap_label,
        .resize = swap_resize, .check = swap_check, .repair = swap_repair,
        .retire = swap_retire, .trim = swap_trim
    },
    .set_uuid = swap_uuid
};
/* A swap provider describes its own namespace-free format geometry. */
static int default_format_profile(IfsFsFormatProfileV2 *p)
{
    if(!p || p->structure_bytes<sizeof(*p))return IFS_FS_INVALID;
    *p=(IfsFsFormatProfileV2){
        .structure_bytes=sizeof(*p), .flags=IFS_FS_FORMAT_ACCEPTS_LABEL,
        .format_variant=4096u, .probe_variant=4096u,
        .exact_block_bytes=4096u, .layout=IFS_FS_LAYOUT_NO_NAMESPACE,
        .minimum_bytes=8192u,
        .recommended_bytes=2048ull*1024u*1024u,
        /* Largest partition length expressible in 512-byte ABI units. */
        .maximum_bytes=((uint64_t)UINT32_MAX + 1u)*4096u + 3584u
    };
    return IFS_FS_OK;
}
static const IfsFsFormatProfileOpsV2 format_profile_ops={
    .header={IFS_FS_GROUP_ABI_V2,sizeof(IfsFsFormatProfileOpsV2),
             IFS_FS_GROUP_FORMAT_PROFILE,0u,IFS_FS_FORMAT_PROFILE_DEFAULT},
    .get_default=default_format_profile
};
static const IfsFsGroupHeaderV2 *group(uint32_t id,
                                       uint32_t minimum, uint32_t maximum)
{
    if (minimum > IFS_FS_GROUP_ABI_V2 ||
        maximum < IFS_FS_GROUP_ABI_V2)
        return NULL;
    if (id == IFS_FS_GROUP_CORE) return &core.header;
    if (id == IFS_FS_GROUP_VOLUME) return &volume.media.volume.header;
    if (id == IFS_FS_GROUP_FORMAT_PROFILE) return &format_profile_ops.header;
    return NULL;
}
static const IfsFsModuleApiV2 api = {
    IFS_FS_COMMON_ABI_V2, sizeof(IfsFsModuleApiV2), "swap",
    IFS_FS_PROFILE_HOSTED,
    IFS_FS_GROUP_BIT(IFS_FS_GROUP_CORE) |
        IFS_FS_GROUP_BIT(IFS_FS_GROUP_VOLUME) |
        IFS_FS_GROUP_BIT(IFS_FS_GROUP_FORMAT_PROFILE),
    group
};
__attribute__((visibility("default")))
const IfsFsModuleApiV2 *infiltrator_filesystem_api_v2(void) { return &api; }

/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <infiltratr/filesystem_module_v2.h>
#include <infiltratr/filesystem_media_v2.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/random.h>
#include <errno.h>
extern const IfsFsModuleApiV2 *infiltrator_filesystem_api_v2(void);
#define CHECK(x) do { if (!(x)) { fprintf(stderr, \
    "check failed at %s:%d: %s\n",__FILE__,__LINE__,#x);exit(1); } } while(0)
static int rd(void *ctx,uint64_t at,void *p,uint32_t n)
{ return pread(*(int *)ctx,p,n,(off_t)at)==(ssize_t)n ? 0 : -1; }
static int read_8k(void *ctx,uint64_t at,void *p,uint32_t n)
{
    CHECK(at % 8192u == 0u && n == 8192u);
    return rd(ctx,at,p,n);
}
static unsigned writes,fail_write;
static int wr(void *ctx,uint64_t at,const void *p,uint32_t n)
{
    if (fail_write && ++writes==fail_write) return -1;
    return pwrite(*(int *)ctx,p,n,(off_t)at)==(ssize_t)n ? 0 : -1;
}
static int write_8k(void *ctx,uint64_t at,const void *p,uint32_t n)
{
    CHECK(at % 8192u == 0u && n == 8192u);
    return wr(ctx,at,p,n);
}
static int flush_fd(void *ctx) { return fsync(*(int *)ctx); }
static void *allocate(void *ctx,size_t n) { (void)ctx; return malloc(n); }
static void release(void *ctx,void *p) { (void)ctx; free(p); }
/* Only the hosted test fixture obtains entropy from Linux. The filesystem
 * production module consumes the Common V2 host callback exclusively. */
static int secure_entropy(void *ctx,void *out,uint32_t bytes)
{
    (void)ctx;
    uint8_t *p=out;
    uint32_t done=0u;
    while(done<bytes) {
        ssize_t got=getrandom(p+done,bytes-done,0u);
        if(got<0 && errno==EINTR)continue;
        if(got<=0)return -1;
        done+=(uint32_t)got;
    }
    return 0;
}
static int unavailable_entropy(void *ctx,void *out,uint32_t bytes)
{ (void)ctx;(void)out;(void)bytes;return -1; }
int main(int argc, char **argv)
{
    const IfsFsModuleApiV2 *api=infiltrator_filesystem_api_v2();
    const IfsFsCoreOpsV2 *core;
    const IfsFsVolumeOpsV2 *volume;
    IfsFsHostRuntimeV2 host={0};
    char path[]="/tmp/ifs-swap-v2.XXXXXX";
    uint32_t variant=0u;
    uint8_t corrupt=0u;
    uint8_t before[4096]={0},after[4096]={0};
    int fd;
    CHECK(ifs_fs_api_v2_valid(api,"swap"));
    CHECK(api->group_mask==(IFS_FS_GROUP_BIT(IFS_FS_GROUP_CORE) |
                            IFS_FS_GROUP_BIT(IFS_FS_GROUP_VOLUME) |
                            IFS_FS_GROUP_BIT(IFS_FS_GROUP_FORMAT_PROFILE)));
    const IfsFsFormatProfileOpsV2 *profile=(const IfsFsFormatProfileOpsV2 *)
        ifs_fs_group_v2(api,IFS_FS_GROUP_FORMAT_PROFILE);
    IfsFsFormatProfileV2 defaults={.structure_bytes=sizeof(defaults)};
    CHECK(profile && profile->get_default &&
          profile->get_default(NULL)==IFS_FS_INVALID);
    CHECK(profile->get_default(&defaults)==IFS_FS_OK &&
          ifs_fs_format_profile_v2_valid(&defaults));
    CHECK(defaults.format_variant==4096u && defaults.probe_variant==4096u &&
          defaults.layout==IFS_FS_LAYOUT_NO_NAMESPACE &&
          defaults.exact_block_bytes==4096u &&
          (defaults.flags&IFS_FS_FORMAT_ACCEPTS_LABEL));
    core=(const IfsFsCoreOpsV2 *)ifs_fs_group_v2(api,IFS_FS_GROUP_CORE);
    volume=(const IfsFsVolumeOpsV2 *)ifs_fs_group_v2(api,IFS_FS_GROUP_VOLUME);
    CHECK(core && volume && core->probe && volume->format);
    /* This is not a bootable volume: no mount, namespace or file callbacks. */
    CHECK(api->runtime_profiles == IFS_FS_PROFILE_HOSTED);
    CHECK(core->header.capabilities == IFS_FS_CORE_PROBE);
    CHECK(!core->mount && !core->unmount && !core->stat &&
          !core->directory_entry && !core->read && !core->write);
    CHECK(volume->header.capabilities==IFS_FS_VOLUME_FORMAT);
    fd=mkstemp(path); CHECK(fd>=0);
    CHECK(unlink(path)==0); CHECK(ftruncate(fd,16*4096)==0);
    host.abi_version=IFS_FS_HOST_ABI_V2;
    host.structure_bytes=sizeof(host);
    host.capabilities=IFS_FS_HOST_READ_ONLY;
    host.volume_bytes=16u*4096u;
    host.logical_sector_bytes=512u;
    host.physical_sector_bytes=4096u;
    host.maximum_transfer_bytes=4096u;
    host.context=&fd;
    host.read_at=rd;
    host.allocate=allocate;
    host.release=release;
    CHECK(ifs_fs_host_v2_valid(&host));
    {
        IfsFsHostRuntimeV2 invalid_host=host;
        invalid_host.abi_version=1u;
        variant=UINT32_MAX;
        CHECK(core->probe(&invalid_host,&variant)==IFS_FS_INVALID && variant==0u);
    }
    variant=UINT32_MAX;
    CHECK(core->probe(&host,&variant)==IFS_FS_NOT_FOUND && variant==0u);
    CHECK(volume->format(&host,4096u,"LD_SWAP",0u)==IFS_FS_ACCESS);
    host.capabilities=IFS_FS_HOST_EXCLUSIVE|IFS_FS_HOST_DURABLE;
    host.write_at=wr; host.flush=flush_fd;
    CHECK(ifs_fs_host_v2_valid(&host));
    /* Common V2 entropy is mandatory for genuine UUIDs. Both absent and
     * failing callbacks must reject formatting without touching the media. */
    CHECK(pread(fd,before,sizeof(before),0)==(ssize_t)sizeof(before));
    CHECK(volume->format(&host,4096u,"LD_SWAP",0u)==IFS_FS_UNSUPPORTED);
    CHECK(pread(fd,after,sizeof(after),0)==(ssize_t)sizeof(after));
    CHECK(memcmp(before,after,sizeof(before))==0);
    host.random_bytes=unavailable_entropy;
    CHECK(volume->format(&host,4096u,"LD_SWAP",0u)==IFS_FS_IO_ERROR);
    CHECK(pread(fd,after,sizeof(after),0)==(ssize_t)sizeof(after));
    CHECK(memcmp(before,after,sizeof(before))==0);
    host.random_bytes=secure_entropy;
    CHECK(volume->format(&host,4096u,"LD_SWAP",0u)==IFS_FS_OK);
    CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==4096u);
    /* A 4 KiB swap header can reside on an 8 KiB logical-sector host.
     * Expose only aligned reads and compare the entire disposable image. */
    {
        IfsFsHostRuntimeV2 large_sector=host;
        uint8_t old_image[16u*4096u], new_image[sizeof(old_image)];
        large_sector.capabilities=IFS_FS_HOST_READ_ONLY;
        large_sector.logical_sector_bytes=8192u;
        large_sector.physical_sector_bytes=8192u;
        large_sector.maximum_transfer_bytes=8192u;
        large_sector.read_at=read_8k;
        large_sector.write_at=NULL;
        large_sector.flush=NULL;
        CHECK(pread(fd,old_image,sizeof(old_image),0)==(ssize_t)sizeof(old_image));
        CHECK(core->probe(&large_sector,&variant)==IFS_FS_OK && variant==4096u);
        CHECK(pread(fd,new_image,sizeof(new_image),0)==(ssize_t)sizeof(new_image));
        CHECK(memcmp(old_image,new_image,sizeof(old_image))==0);
    }
    uint8_t uuid1[16]={0},uuid2[16]={0};
    CHECK(pread(fd,uuid1,sizeof(uuid1),1036)==(ssize_t)sizeof(uuid1));
    CHECK((uuid1[6]&0xf0u)==0x40u && (uuid1[8]&0xc0u)==0x80u);
    CHECK(volume->format(&host,4096u,"SECOND_SWAP",0u)==IFS_FS_OK);
    CHECK(pread(fd,uuid2,sizeof(uuid2),1036)==(ssize_t)sizeof(uuid2));
    CHECK((uuid2[6]&0xf0u)==0x40u && (uuid2[8]&0xc0u)==0x80u);
    CHECK(memcmp(uuid1,uuid2,sizeof(uuid1))!=0);
    CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==4096u);
    CHECK(volume->format(&host,4096u,"LD_SWAP",1u)==IFS_FS_UNSUPPORTED);
    CHECK(volume->format(&host,6000u,"LD_SWAP",0u)==IFS_FS_UNSUPPORTED);
    /* A committed SWAPSPACE2 header cannot list the same bad page twice.
     * Neither duplicate nor out-of-range metadata may be accepted. */
    {
        const uint8_t two[4]={2u,0u,0u,0u};
        const uint8_t zero[4]={0u,0u,0u,0u};
        const uint8_t bad[4]={16u,0u,0u,0u};
        CHECK(pwrite(fd,two,4u,1032)==4);
        CHECK(pwrite(fd,two,4u,1536)==4);
        CHECK(pwrite(fd,two,4u,1540)==4);
        CHECK(core->probe(&host,&variant)==IFS_FS_CORRUPT);
        CHECK(pwrite(fd,bad,4u,1540)==4);
        CHECK(core->probe(&host,&variant)==IFS_FS_CORRUPT);
        CHECK(pwrite(fd,zero,4u,1032)==4);
        CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==4096u);
    }
    /* The page-end field also carries Linux suspend signatures. A
     * read-only probe must not mistake a saved image for an empty disk
     * or alter the data. Formatting is a separate explicit operation. */
    {
        const uint8_t signatures[][10]={
            "S1SUSPEND","S2SUSPEND","ULSUSPEND","LINHIB0001",
            {0xedu,0xc3u,0x02u,0xe9u,0x98u,0x56u,0xe5u,0x0cu,0u,0u}
        };
        for(size_t i=0;i<sizeof(signatures)/sizeof(signatures[0]);++i) {
            uint8_t observed[10];
            CHECK(pwrite(fd,signatures[i],10u,4096u-10u)==10);
            variant=UINT32_MAX;
            CHECK(core->probe(&host,&variant)==IFS_FS_UNSUPPORTED && variant==0u);
            CHECK(pread(fd,observed,10u,4096u-10u)==10);
            CHECK(!memcmp(observed,signatures[i],10u));
        }
        CHECK(volume->format(&host,4096u,"RESTORED",0u)==IFS_FS_OK);
        /* No usable swap pages remain when every page is bad. */
        const uint8_t fifteen[4]={15u,0u,0u,0u};
        const uint8_t zero[4]={0u,0u,0u,0u};
        CHECK(pwrite(fd,fifteen,4u,1032u)==4);
        for(uint32_t i=1u;i<=15u;++i) {
            const uint8_t number[4]={(uint8_t)i,0u,0u,0u};
            CHECK(pwrite(fd,number,4u,1536u+(i-1u)*4u)==4);
        }
        CHECK(core->probe(&host,&variant)==IFS_FS_CORRUPT);
        CHECK(pwrite(fd,zero,4u,1032u)==4);
        CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==4096u);
    }
    CHECK(pwrite(fd,&corrupt,1u,4095)==1);
    CHECK(core->probe(&host,&variant)!=IFS_FS_OK);
    /* Independently inspect every supported native page geometry, including
     * replacement of a larger header by a smaller one. */
    CHECK(ftruncate(fd,16u*65536u)==0);
    host.volume_bytes=16u*65536u;
    const uint32_t sizes[]={65536u,32768u,16384u,8192u,4096u};
    for (unsigned i=0;i<sizeof(sizes)/sizeof(sizes[0]);++i) {
        uint8_t magic[10],last[4];
        CHECK(volume->format(&host,sizes[i],"PAGE_TEST",0u)==IFS_FS_OK);
        CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==sizes[i]);
        CHECK(pread(fd,magic,sizeof(magic),sizes[i]-10u)==(ssize_t)sizeof(magic));
        CHECK(!memcmp(magic,"SWAPSPACE2",10u));
        CHECK(pread(fd,last,sizeof(last),1028)==(ssize_t)sizeof(last));
        uint32_t last_page=(uint32_t)last[0]|((uint32_t)last[1]<<8)|
                           ((uint32_t)last[2]<<16)|((uint32_t)last[3]<<24);
        CHECK(last_page==host.volume_bytes/sizes[i]-1u);
        if(i) {
            CHECK(pread(fd,magic,sizeof(magic),sizes[i-1u]-10u)==(ssize_t)sizeof(magic));
            CHECK(memcmp(magic,"SWAPSPACE2",10u)!=0);
        }
    }
    /* Interrupt a reformat after retiring the old magic but before the
     * new unsigned header is complete. No valid signature may survive. */
    writes=0u;fail_write=2u;
    CHECK(volume->format(&host,8192u,"INTERRUPTED",0u)==IFS_FS_IO_ERROR);
    fail_write=0u;
    CHECK(core->probe(&host,&variant)==IFS_FS_NOT_FOUND && variant==0u);
    CHECK(volume->format(&host,8192u,"RECOVERED",0u)==IFS_FS_OK);
    CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==8192u);
    /* The smallest swap page occupies half an 8 KiB logical sector. The
     * formatter may only change the first half, even on signature publish. */
    {
        IfsFsHostRuntimeV2 wide=host;
        uint8_t witness[4096], observed[sizeof(witness)];
        memset(witness,0x5a,sizeof(witness));
        CHECK(pwrite(fd,witness,sizeof(witness),4096)==(ssize_t)sizeof(witness));
        wide.logical_sector_bytes=wide.physical_sector_bytes=8192u;
        wide.maximum_transfer_bytes=8192u;
        wide.read_at=read_8k;
        wide.write_at=write_8k;
        CHECK(volume->format(&wide,4096u,"SUBSECTOR",0u)==IFS_FS_OK);
        CHECK(core->probe(&wide,&variant)==IFS_FS_OK && variant==4096u);
        CHECK(pread(fd,observed,sizeof(observed),4096)==(ssize_t)sizeof(observed));
        CHECK(!memcmp(observed,witness,sizeof(witness)));
    }
    {
        uint8_t tail[512], observed[sizeof(tail)], last[4];
        const off_t tail_at=17u*4096u;
        host.volume_bytes=(uint64_t)tail_at+sizeof(tail);
        CHECK(ftruncate(fd,(off_t)host.volume_bytes)==0);
        memset(tail,0x9d,sizeof(tail));
        CHECK(pwrite(fd,tail,sizeof(tail),tail_at)==(ssize_t)sizeof(tail));
        CHECK(volume->format(&host,4096u,"TAIL",0u)==IFS_FS_OK);
        CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==4096u);
        CHECK(pread(fd,last,sizeof(last),1028)==(ssize_t)sizeof(last));
        CHECK(last[0]==16u && !last[1] && !last[2] && !last[3]);
        CHECK(pread(fd,observed,sizeof(observed),tail_at)==(ssize_t)sizeof(observed));
        CHECK(!memcmp(observed,tail,sizeof(tail)));
        /* Formatting and probing only access the header. Model the complete
         * 32-bit last-page boundary without allocating a multi-terabyte file. */
        host.volume_bytes=(UINT64_C(1)<<32)*4096u;
        CHECK(volume->format(&host,4096u,"MAX",0u)==IFS_FS_OK);
        CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==4096u);
        CHECK(pread(fd,last,sizeof(last),1028)==(ssize_t)sizeof(last));
        CHECK(last[0]==255u && last[1]==255u && last[2]==255u && last[3]==255u);
        host.volume_bytes+=4096u;
        CHECK(volume->format(&host,4096u,"TOO_LARGE",0u)==IFS_FS_UNSUPPORTED);
        CHECK(defaults.maximum_bytes==((UINT64_C(1)<<32)*4096u)+3584u);
    }
    /* The unmodified first page came from util-linux 2.12r for amd64.
     * Keep the remaining image sparse, as it was when the oracle wrote it. */
    CHECK(argc==2);
    int foreign=open(argv[1],O_RDONLY);
    CHECK(foreign>=0 && read(foreign,before,sizeof(before))==(ssize_t)sizeof(before));
    CHECK(close(foreign)==0 && ftruncate(fd,0)==0 && ftruncate(fd,1048576)==0);
    CHECK(pwrite(fd,before,sizeof(before),0)==(ssize_t)sizeof(before));
    host.volume_bytes=1048576;
    host.random_bytes=NULL;
    const uint32_t legacy=UINT32_C(0x80000000);
    for (uint32_t sector=512;sector<=4096;sector*=2) {
        host.logical_sector_bytes=sector;
        CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==(legacy|4096u));
    }
    CHECK(volume->format(&host,legacy|4096u,"NO_LABEL",0u)==IFS_FS_UNSUPPORTED);
    CHECK(pread(fd,after,sizeof(after),0)==(ssize_t)sizeof(after));
    CHECK(!memcmp(after,before,sizeof(after)));
    for (unsigned i=0;i<sizeof(sizes)/sizeof(sizes[0]);++i) {
        uint8_t header[65536];
        const uint32_t page=sizes[i];
        CHECK(volume->format(&host,legacy|page,"",0u)==IFS_FS_OK);
        CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==(legacy|page));
        CHECK(pread(fd,header,page,0)==(ssize_t)page);
        CHECK(!memcmp(header+page-10u,"SWAP-SPACE",10));
        uint32_t usable=0;
        for (uint32_t bit=0;bit<(page-10u)*8u;++bit) {
            const int set=(header[bit/8u]>>(bit%8u))&1u;
            CHECK(set==(bit>0u && bit<host.volume_bytes/page));
            usable+=(uint32_t)set;
        }
        CHECK(usable+1==host.volume_bytes/page);
    }
    uint8_t invalid=0xff;
    CHECK(pwrite(fd,&invalid,1,0)==1 && core->probe(&host,&variant)==IFS_FS_CORRUPT);
    invalid=0xfe;
    CHECK(pwrite(fd,&invalid,1,0)==1);
    invalid=1;
    CHECK(pwrite(fd,&invalid,1,32)==1 && core->probe(&host,&variant)==IFS_FS_CORRUPT);
    invalid=0;
    CHECK(pwrite(fd,&invalid,1,32)==1 && core->probe(&host,&variant)==IFS_FS_OK);
    host.volume_bytes=((uint64_t)(4096u-10u)*8u+1u)*4096u;
    CHECK(volume->format(&host,legacy|4096u,"",0u)==IFS_FS_UNSUPPORTED);
    host.volume_bytes=1048576u;
    host.random_bytes=secure_entropy;
    CHECK(volume->format(&host,8192u,"CURRENT",0u)==IFS_FS_OK);
    CHECK(core->probe(&host,&variant)==IFS_FS_OK && variant==8192u);
    /* Drive the size-negotiated offline tail through the production DSO.
     * The independent v0 fixture above also establishes its original slot
     * map, including the final clear bitmap bytes beyond page 223. */
    const IfsFsVolumeMediaOpsV2 *media = ifs_fs_volume_media_v2(api);
    CHECK(media && media->media_capabilities == IFS_FS_MEDIA_ALL);
    IfsFsMediaTargetV2 target = {&host, 0};
    IfsFsMediaInfoV2 info = {.structure_bytes=sizeof(info)};
    uint64_t issues = 99, repairs = 99;
    CHECK(media->inspect(&target,&info)==IFS_FS_OK && info.unit_bytes==8192);
    CHECK(info.managed_bytes==1048576 && info.free_bytes==1048576-8192);
    CHECK(!memcmp(info.label,"CURRENT",7) && info.label_bytes==7);
    uint8_t old_uuid[16];
    memcpy(old_uuid,info.uuid,sizeof(old_uuid));
    const uint8_t name[] = {0xe2,0x98,0x83,'x'};
    CHECK(media->set_label(&target,name,sizeof(name))==IFS_FS_OK);
    CHECK(media->resize(&target,12u*8192)==IFS_FS_OK);
    CHECK(media->retire(&target,3u*8192,2u*8192)==IFS_FS_OK);
    CHECK(media->retire(&target,3u*8192,2u*8192)==IFS_FS_OK);
    CHECK(media->inspect(&target,&info)==IFS_FS_OK && !memcmp(info.uuid,old_uuid,16));
    CHECK(info.label_bytes==sizeof(name) && !memcmp(info.label,name,sizeof(name)));
    CHECK(info.managed_bytes==12u*8192 && info.usable_bytes==9u*8192 && info.unusable_units==2);
    IfsFsAllocationRangeV2 ranges[6];
    uint32_t nr=0;
    CHECK(media->map(&target,0,ranges,6,&nr)==IFS_FS_OK && nr==5);
    CHECK(ranges[2].physical_offset==3u*8192 && ranges[2].length==2u*8192);
    CHECK(ranges[2].state==IFS_FS_SPACE_RESERVED && ranges[3].state==IFS_FS_SPACE_FREE);
    CHECK(media->check(&target,&issues)==IFS_FS_OK && issues==0);
    CHECK(media->repair(&target,&repairs)==IFS_FS_OK && repairs==0);
    CHECK(media->trim(&target,8192,8192)==IFS_FS_UNSUPPORTED);
    CHECK(media->resize(&target,host.volume_bytes)==IFS_FS_OK);
    const uint8_t count_three[4]={3}, duplicate_three[4]={3};
    CHECK(pwrite(fd,duplicate_three,4,1544)==4 && pwrite(fd,count_three,4,1032)==4);
    CHECK(media->check(&target,&issues)==IFS_FS_CORRUPT && issues==1);
    CHECK(media->repair(&target,&repairs)==IFS_FS_OK && repairs==1);
    CHECK(media->check(&target,&issues)==IFS_FS_OK && !issues);
    CHECK(media->inspect(&target,&info)==IFS_FS_OK && info.unusable_units==2);
    host.capabilities=IFS_FS_HOST_READ_ONLY; host.write_at=NULL; host.flush=NULL;
    CHECK(media->inspect(&target,&info)==IFS_FS_OK && !(info.flags&IFS_FS_MEDIA_HAS_FREE));
    CHECK(media->map(&target,8192,ranges,1,&nr)==IFS_FS_OK && nr==1 &&
          ranges[0].state==IFS_FS_SPACE_UNKNOWN);
    CHECK(media->set_label(&target,name,sizeof(name))==IFS_FS_ACCESS);
    CHECK(media->repair(&target,&repairs)==IFS_FS_ACCESS && !repairs);
    CHECK(close(fd)==0);
    return 0;
}

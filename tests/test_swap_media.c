/* SPDX-License-Identifier: GPL-3.0-or-later
 * The test loads the shipped ELF by path. The storage host has independent
 * volatile and stable byte arrays and can cut power during any transfer or
 * barrier. A cold caller can access only the resulting stable bytes.
 */
#define _POSIX_C_SOURCE 200809L
#include <infiltratr/filesystem_media_v2.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MUST(x) do { if (!(x)) { fprintf(stderr,"%s:%d: %s\n",__FILE__,__LINE__,#x); exit(1); } } while (0)
#define V0 UINT32_C(0x80000000)
#define BIG UINT32_C(0x10000000)
#define BE32 UINT32_C(0x40000000)
#define BE64 UINT32_C(0x20000000)
typedef struct {
    size_t bytes;
    uint8_t *live, *stable;
    uint32_t sector, event, stop, cut, allocs, fail_alloc, outstanding;
    uint32_t reads, fail_read, discards;
    int offline, cancel;
} Disk;
static const IfsFsVolumeMediaOpsV2 *media;
static const IfsFsCoreOpsV2 *core;

static int readable(void *ctx, uint64_t at, void *dest, uint32_t n)
{
    Disk *d = ctx;
    MUST(n && n <= d->sector && !(at % d->sector) && !(n % d->sector));
    MUST(at <= d->bytes && n <= d->bytes-at);
    if (d->offline || ++d->reads == d->fail_read) return -1;
    memcpy(dest,d->live+at,n);
    return 0;
}

static int writable(void *ctx, uint64_t at, const void *src, uint32_t n)
{
    Disk *d = ctx;
    MUST(n == d->sector && !(at % d->sector) && at <= d->bytes && n <= d->bytes-at);
    if (d->offline) return -1;
    if (++d->event == d->stop) {
        /* Some devices persist a prefix even when the failed write never
         * returns to the caller. Unflushed writes in other sectors are lost. */
        size_t bytes = d->cut < n ? d->cut : n;
        memcpy(d->stable+at,src,bytes);
        d->offline = 1;
        return -1;
    }
    memcpy(d->live+at,src,n);
    return 0;
}

static int barrier(void *ctx)
{
    Disk *d = ctx;
    if (d->offline) return -1;
    if (++d->event == d->stop) {
        if (d->cut != 0) memcpy(d->stable,d->live,d->bytes);
        d->offline = 1;
        return -1;
    }
    memcpy(d->stable,d->live,d->bytes);
    return 0;
}

static int discard(void *ctx, uint64_t at, uint64_t n)
{
    Disk *d=ctx;
    MUST(at <= d->bytes && n <= d->bytes-at);
    ++d->discards;
    memset(d->live+at,0,(size_t)n);
    return 0;
}

static void *allocate(void *ctx, size_t n)
{
    Disk *d = ctx;
    if (++d->allocs == d->fail_alloc) return NULL;
    void *p = malloc(n);
    if (p) ++d->outstanding;
    return p;
}

static void release(void *ctx, void *p)
{
    Disk *d=ctx;
    MUST(p && d->outstanding);
    --d->outstanding;
    free(p);
}

static int cancelled(void *ctx) { return ((Disk *)ctx)->cancel; }
static int entropy(void *ctx, void *dest, uint32_t n)
{
    (void)ctx;
    memset(dest,0x4b,n);
    return 0;
}
static IfsFsHostRuntimeV2 host(Disk *d)
{
    return (IfsFsHostRuntimeV2){
        .abi_version=IFS_FS_HOST_ABI_V2, .structure_bytes=sizeof(IfsFsHostRuntimeV2),
        .capabilities=IFS_FS_HOST_EXCLUSIVE | IFS_FS_HOST_DURABLE | IFS_FS_HOST_DISCARD | IFS_FS_HOST_CANCEL,
        .volume_bytes=d->bytes,.logical_sector_bytes=d->sector,.physical_sector_bytes=d->sector,
        .maximum_transfer_bytes=d->sector,.context=d,.read_at=readable,.write_at=writable,
        .flush=barrier,.discard=discard,.allocate=allocate,.release=release,
        .cancelled=cancelled,.random_bytes=entropy
    };
}
static Disk disk(size_t bytes, uint32_t sector)
{
    Disk d={.bytes=bytes,.sector=sector,.live=calloc(1,bytes),.stable=calloc(1,bytes)};
    MUST(d.live && d.stable);
    return d;
}
static void destroy(Disk *d)
{
    MUST(!d->outstanding);
    free(d->live);
    free(d->stable);
}
static void restore(Disk *d, const uint8_t *image)
{
    memcpy(d->live,image,d->bytes);
    memcpy(d->stable,image,d->bytes);
    d->event=d->stop=d->cut=d->allocs=d->fail_alloc=d->reads=d->fail_read=0;
    d->offline=d->cancel=0;
}

static void exercise_layout(uint32_t variant, uint32_t sector)
{
    const uint32_t page = variant & UINT32_C(0xfffff);
    Disk d=disk(16u*page,sector);
    IfsFsHostRuntimeV2 h=host(&d);
    IfsFsMediaTargetV2 target={&h,variant};
    for (size_t i=0;i<d.bytes;++i) d.live[i]=(uint8_t)(i*17u+5u);
    memcpy(d.stable,d.live,d.bytes);
    MUST(media->volume.format(&h,variant,(variant & V0)?"":"format",0)==IFS_FS_OK);
    size_t size=d.bytes;
    uint8_t *before=malloc(size);
    MUST(before);
    memcpy(before,d.live,size);
    MUST(media->retire(&target,2u*page,2u*page)==IFS_FS_OK);
    MUST(media->retire(&target,2u*page,2u*page)==IFS_FS_OK);
    MUST(!memcmp(before+page,d.live+page,size-page));
    IfsFsMediaInfoV2 info={.structure_bytes=sizeof(info)};
    MUST(media->inspect(&target,&info)==IFS_FS_OK && info.unusable_units==2);
    MUST(info.usable_bytes==13u*page && info.free_bytes==info.usable_bytes);
    MUST(media->resize(&target,8u*page)==IFS_FS_OK);
    MUST(media->inspect(&target,&info)==IFS_FS_OK && info.managed_bytes==8u*page);
    MUST(info.free_bytes==5u*page && info.unusable_units==2);
    MUST(media->resize(&target,size)==IFS_FS_OK);
    uint64_t next=0,unknown=0;
    do {
        IfsFsAllocationRangeV2 range;
        uint32_t nr=99;
        uint64_t begin=next;
        int rc=media->map(&target,begin,&range,1,&nr);
        MUST(ifs_fs_allocation_page_v2_valid(size,begin,rc,&range,1,nr,&next,&unknown));
        if (rc==IFS_FS_END) break;
        MUST(range.state==((begin==0 || begin==2u*page)?IFS_FS_SPACE_RESERVED:IFS_FS_SPACE_FREE));
    } while (1);
    MUST(next==size && !unknown);
    MUST(media->trim(&target,0,page)==IFS_FS_ACCESS && !d.discards);
    MUST(media->trim(&target,page,2u*page)==IFS_FS_ACCESS && !d.discards);
    uint32_t cutpage = sector > page ? sector : page;
    MUST(media->trim(&target,8u*page,cutpage)==IFS_FS_OK && d.discards==1);
    uint64_t count=9;
    MUST(media->check(&target,&count)==IFS_FS_OK && !count);
    d.cancel=1;
    uint32_t old=d.event;
    MUST(media->resize(&target,10u*page)==IFS_FS_BUSY);
    MUST(media->volume.format(&h,variant,"",0)==IFS_FS_BUSY && old==d.event);
    free(before);
    destroy(&d);
}

static void cold_recovery(uint32_t variant, uint32_t sector)
{
    uint32_t page=variant & UINT32_C(0xfffff);
    Disk d=disk(8u*page,sector);
    IfsFsHostRuntimeV2 h=host(&d);
    IfsFsMediaTargetV2 target={&h,variant};
    MUST(media->volume.format(&h,variant,"",0)==IFS_FS_OK);
    uint8_t *original=malloc(d.bytes), *desired=malloc(page);
    MUST(original && desired);
    memcpy(original,d.stable,d.bytes);
    d.event=0;
    MUST(media->retire(&target,2u*page,2u*page)==IFS_FS_OK);
    memcpy(desired,d.stable,page);
    unsigned events=d.event;
    MUST(events>=15);
    /* Cut at the exact byte offsets where a torn logical-sector write can
     * change the signature, locator, bad-page count, list or v0 bitmap. */
    uint32_t cuts[]={0,1,2,3,4,5,6,7,8,9,10,31,sector/2,sector-12,sector-10,sector-9,sector-8,
                     sector-7,sector-6,sector-5,sector-1,sector,page-10,page-9,page-8,page-7,page-6,page-5};
    for (uint32_t stop=1;stop<=events;++stop) {
        for (size_t j=0;j<sizeof(cuts)/sizeof(*cuts);++j) {
            restore(&d,original);
            d.stop=stop; d.cut=cuts[j];
            MUST(media->retire(&target,2u*page,2u*page)!=IFS_FS_OK && d.offline);
            MUST(!d.outstanding);
            memcpy(d.live,d.stable,d.bytes);
            d.offline=0; d.stop=0;
            uint64_t repairs=99, errors=99;
            if (media->repair(&target,&repairs)!=IFS_FS_OK) {
                fprintf(stderr,"recovery failed variant=%x sector=%u event=%u cut=%u\n",variant,sector,stop,cuts[j]);
                exit(1);
            }
            MUST(media->check(&target,&errors)==IFS_FS_OK && !errors);
            MUST(!memcmp(d.stable,original,page) || !memcmp(d.stable,desired,page));
            MUST(!memcmp(d.stable+2u*page,original+2u*page,d.bytes-2u*page));
            MUST(media->repair(&target,&repairs)==IFS_FS_OK && !repairs);
        }
    }
    restore(&d,original);
    MUST(media->retire(&target,2u*page,2u*page)==IFS_FS_OK);
    unsigned allocations=d.allocs, reads=d.reads;
    for (uint32_t fail=1;fail<=allocations+reads;++fail) {
        restore(&d,original);
        if (fail<=allocations) d.fail_alloc=fail;
        else d.fail_read=fail-allocations;
        int rc=media->retire(&target,2u*page,2u*page);
        MUST(rc!=IFS_FS_OK && !d.outstanding);
        d.fail_alloc=d.fail_read=0;
        uint64_t repairs;
        MUST(media->repair(&target,&repairs)==IFS_FS_OK);
        MUST(!memcmp(d.stable,original,page) || !memcmp(d.stable,desired,page));
    }
    printf("verified %u interruption points x %zu cuts, %u allocations, %u reads (variant %08x, sector %u)\n",
           events,sizeof(cuts)/sizeof(*cuts),allocations,reads,variant,sector);
    free(original); free(desired); destroy(&d);
}

static void foreign(const char *path, uint32_t page, uint32_t order)
{
    FILE *f=fopen(path,"rb+");
    MUST(f && fseek(f,0,SEEK_END)==0);
    long length=ftell(f);
    MUST(length>0 && fseek(f,0,SEEK_SET)==0);
    Disk d=disk((size_t)length,512);
    MUST(fread(d.live,1,d.bytes,f)==d.bytes);
    memcpy(d.stable,d.live,d.bytes);
    IfsFsHostRuntimeV2 h=host(&d);
    IfsFsMediaTargetV2 t={&h,0};
    IfsFsMediaInfoV2 info={.structure_bytes=sizeof(info)};
    MUST(media->inspect(&t,&info)==IFS_FS_OK && info.unit_bytes==page && info.byte_order==order);
    MUST(info.label_bytes==7 && !memcmp(info.label,"foreign",7));
    MUST(info.managed_bytes==d.bytes && info.usable_bytes==d.bytes-page);
    const uint8_t expected[]={0x12,0x34,0x56,0x78,0x9a,0xbc,0x4d,0xef,0xa1,0x23,0x45,0x67,0x89,0xab,0xcd,0xef};
    MUST(!memcmp(info.uuid,expected,16));
    const uint8_t label[]={'s','w','a','p','-',0xe2,0x98,0x83};
    MUST(media->set_label(&t,label,sizeof(label))==IFS_FS_OK);
    MUST(media->retire(&t,3u*page,page)==IFS_FS_OK);
    MUST(media->resize(&t,8u*page)==IFS_FS_OK);
    MUST(media->inspect(&t,&info)==IFS_FS_OK && info.unusable_units==1);
    MUST(info.free_bytes==6u*page && !memcmp(info.uuid,expected,16));
    MUST(fseek(f,0,SEEK_SET)==0 && fwrite(d.stable,1,d.bytes,f)==d.bytes && fclose(f)==0);
    destroy(&d);
}

static void *thread_work(void *arg)
{
    uint32_t v=*(const uint32_t *)arg;
    for (unsigned i=0;i<3;++i) exercise_layout(v,512);
    return NULL;
}

int main(int argc,char **argv)
{
    MUST(argc==2 || argc==5);
    void *so=dlopen(argv[1],RTLD_NOW|RTLD_LOCAL);
    MUST(so);
    IfsFsModuleApiEntryV2 entry;
    void *symbol=dlsym(so,IFS_FS_COMMON_EXPORT_V2);
    MUST(symbol && sizeof(entry)==sizeof(symbol));
    memcpy(&entry,&symbol,sizeof(entry));
    const IfsFsModuleApiV2 *api=entry();
    MUST(ifs_fs_api_v2_valid(api,"swap") && api->runtime_profiles==IFS_FS_PROFILE_HOSTED);
    media=ifs_fs_volume_media_v2(api);
    core=(const void *)ifs_fs_group_v2(api,IFS_FS_GROUP_CORE);
    MUST(media && media->media_capabilities==IFS_FS_MEDIA_ALL && core->header.capabilities==IFS_FS_CORE_PROBE);
    if (argc==5) foreign(argv[2],(uint32_t)strtoul(argv[3],NULL,10),(uint32_t)strtoul(argv[4],NULL,10));
    else {
        uint32_t layouts[]={0,BIG,V0,V0|BE32,V0|BE64};
        for (uint32_t page=4096;page<=65536;page*=2)
            for (unsigned j=0;j<5;++j) exercise_layout(page|layouts[j],512);
        cold_recovery(4096,512); cold_recovery(BIG|4096,8192);
        cold_recovery(V0|4096,4096);
        uint32_t variants[]={4096,BIG|8192,V0|BE32|4096,V0|BE64|8192};
        pthread_t threads[4];
        for (unsigned i=0;i<4;++i) MUST(!pthread_create(&threads[i],NULL,thread_work,&variants[i]));
        for (unsigned i=0;i<4;++i) MUST(!pthread_join(threads[i],NULL));
    }
    MUST(dlclose(so)==0);
    return 0;
}

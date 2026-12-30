/* Read-only NTFS media reader. No filesystem mount, recovery or writes.
 * Scan allocated FILE records, then revalidate the volume and record on open.
 * Only ordinary, fully initialized, single-attribute DATA streams are supported. */
#include "ntfs_ro.h"
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#ifndef PLAT_NULL_CONSOLE
#include "osd.h"
#include <orbis/libkernel.h>
#define TRACE(...) osd_log(__VA_ARGS__)
#else
#define TRACE(...) ((void)0)
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef uint8_t U;
typedef uint64_t Q;
#define LIMIT ((Q)INT64_MAX)
#define BLOCK 65536
#define MAX_RUNS 1024
typedef struct { Q start, len; } Run;
typedef struct {
    Q size;
    int count;
    Run runs[MAX_RUNS];
    U resident[4096];
} Stream;
typedef struct {
    int fd;
    Q base, bytes, serial, pos;
    unsigned cluster, record;
    Stream mft, file;
    U storage[BLOCK+4095], rec[4096];
    U *buf;
    unsigned alignment, sector_size;
    int stage, io_error;
} Disk;

static Q le(const U *p, int n)
{
    Q x = 0;
    while (n) x = (x << 8) | p[--n];
    return x;
}
static unsigned w(const U *p) { return (unsigned)le(p,2); }
static unsigned d(const U *p) { return (unsigned)le(p,4); }

/* Native PS4 descriptors stay in libkernel for their entire lifetime.
 * Host fixtures use POSIX. Never request write access or change privileges. */
static int disk_open(const char *path)
{
#ifdef PLAT_NULL_CONSOLE
    int fd=open(path,O_RDONLY);
    return fd<0 ? -errno : fd;
#else
    return sceKernelOpen(path,O_RDONLY,0);
#endif
}
static void disk_close(int fd)
{
#ifdef PLAT_NULL_CONSOLE
    close(fd);
#else
    sceKernelClose(fd);
#endif
}
static ssize_t disk_read_at(int fd,U *buf,unsigned size,off_t offset)
{
#ifdef PLAT_NULL_CONSOLE
    if (lseek(fd,offset,SEEK_SET)!=offset) return -errno;
    ssize_t n=read(fd,buf,size);
    return n<0 ? -errno : n;
#else
    off_t pos=sceKernelLseek(fd,offset,SEEK_SET);
    if (pos!=offset) return pos<0 ? pos : -EIO;
    return (ssize_t)sceKernelRead(fd,buf,size);
#endif
}

/* USB devices can require aligned offsets and transfer lengths. */
static int raw(Disk *s, Q off, void *dst, unsigned n)
{
    U *out = dst;
    if (off > LIMIT - n - BLOCK) return 0;
    while (n) {
        unsigned skip = off % s->alignment, take = n < BLOCK-skip ? n : BLOCK-skip;
        unsigned bytes = (skip + take + s->alignment-1) & ~(s->alignment-1);
        ssize_t got=disk_read_at(s->fd,s->buf,bytes,(off_t)(off-skip));
        if (got < (ssize_t)(skip+take)) {
            s->io_error=got<0 ? (int)got : -EIO;
            return 0;
        }
        memcpy(out,s->buf+skip,take);
        out += take;
        off += take;
        n -= take;
    }
    return 1;
}
static int fetch(Disk *s, Stream *f, Q off, U *out, unsigned n)
{
    if (off > f->size || n > f->size-off) return 0;
    if (!f->count) {
        if (off+n > sizeof(f->resident)) return 0;
        memcpy(out,f->resident+off,n);
        return 1;
    }
    for (int i=0; i<f->count && n; i++) {
        Run r=f->runs[i];
        if (off >= r.len) { off-=r.len; continue; }
        unsigned take = r.len-off < n ? (unsigned)(r.len-off) : n;
        if (!raw(s,s->base+r.start+off,out,take)) return 0;
        n-=take;
        out+=take;
        off=0;
    }
    return !n;
}

static int unpack(Disk *s)
{
    U *p=s->rec;
    unsigned a=w(p+4), count=w(p+6);
    if (memcmp(p,"FILE",4) || !(w(p+22)&1) || le(p+32,8) ||
        count!=s->record/512+1 || a<42 || a+2*count>510 ||
        d(p+24)>s->record || w(p+20)<a+2*count) return 0;
    for (unsigned i=1; i<count; i++) {
        U *end=p+512*i-2;
        if (w(end)!=w(p+a)) return 0;
        memcpy(end,p+a+2*i,2);
    }
    return 1;
}
static U *attribute(Disk *s, unsigned type)
{
    U *p=s->rec;
    unsigned end=d(p+24);
    for (unsigned i=w(p+20); i+24<=end; ) {
        U *a=p+i;
        unsigned len=d(a+4);
        if (d(a)==0xffffffff || len<24 || len>end-i) break;
        if (d(a)==type && !a[9]) {
            if (a[8]) return len>=64 ? a : NULL;
            unsigned k=w(a+20);
            if (k>=24 && k<=len && d(a+16)<=len-k &&
                (type!=48 || (d(a+16)>=66 && a[k+65]!=2))) return a;
        }
        i+=len;
    }
    return NULL;
}
static int stream(Disk *s, Stream *f)
{
    U *a=attribute(s,128);
    if (!a || w(a+12) || (w(s->rec+22)&2)) return 0;
    f->count=0;
    if (!a[8]) {
        f->size=d(a+16);
        if (f->size>sizeof(f->resident)) return 0;
        memcpy(f->resident,a+w(a+20),f->size);
        return 1;
    }
    unsigned i=w(a+32), end=d(a+4);
    f->size=le(a+48,8);
    if (i<64 || le(a+16,8) || !f->size || f->size>s->bytes ||
        le(a+56,8)!=f->size) return 0;
    Q lcn=0, total=0, clusters=s->bytes/s->cluster;
    while (i<end && a[i]) {
        int n=a[i]&15, m=a[i]>>4;
        i++;
        if (!n || !m || n>8 || m>8 || i+n+m>end || f->count>=MAX_RUNS) return 0;
        Q len=le(a+i,n), delta=le(a+i+n,m);
        i+=n+m;
        if (m<8 && (a[i-1]&128)) delta |= UINT64_MAX << (8*m);
        lcn+=delta; /* NTFS encodes relative signed cluster numbers. */
        if (!len || lcn>=clusters || len>clusters-lcn || len>clusters-total) return 0;
        f->runs[f->count++]=(Run){lcn*s->cluster,len*s->cluster};
        total+=len;
    }
    return i<end && total*s->cluster>=f->size;
}

static int volume(Disk *s, Q sector, Q serial)
{
    U b[512];
    if (sector>LIMIT/512 || !raw(s,sector*512,b,512)) return 0;
    if (s->stage<2) s->stage=2;
    if (memcmp(b+3,"NTFS    ",8)) return 0;
    if (s->stage<3) { s->stage=3; s->sector_size=w(b+11); }
    if (w(b+11)!=512 || !b[13] || (b[13]&(b[13]-1)) || w(b+510)!=0xaa55) return 0;
    s->stage=4;
    s->serial=le(b+72,8);
    if (serial && s->serial!=serial) return 0;
    s->base=sector*512;
    Q sectors=le(b+40,8), mft=le(b+48,8);
    if (!sectors || sectors>(LIMIT-s->base)/512) return 0;
    s->bytes=sectors*512;
    s->cluster=512u*b[13];
    int code=(int8_t)b[64];
    if (code < -12 || !code) return 0;
    s->record=code<0 ? 1u<<(-code) : (unsigned)code*s->cluster;
    return s->record>=512 && s->record<=4096 && !(s->record%512) &&
        mft<s->bytes/s->cluster && raw(s,s->base+mft*s->cluster,s->rec,s->record) &&
        unpack(s) && stream(s,&s->mft) && s->mft.count;
}
static int probe(Disk *s,Q serial)
{
    U b[512], entry[128];
    if (volume(s,0,serial)) return 1;
    if (!raw(s,0,b,512) || w(b+510)!=0xaa55) return 0;
    for (int i=446; i<510; i+=16)
        if (b[i+4]==7 && volume(s,d(b+i+8),serial)) return 1;
    if (!raw(s,512,b,512) || memcmp(b,"EFI PART",8) || d(b+84)!=128) return 0;
    Q table=le(b+72,8);
    if (table>LIMIT/512-128) return 0;
    for (unsigned i=0;i<d(b+80) && i<128;i++) {
        if (!raw(s,table*512+i*128,entry,128)) return 0;
        if (le(entry+32,8) && volume(s,le(entry+32,8),serial)) return 1;
    }
    return 0;
}
static void release(void *handle)
{
    Disk *s=handle;
    if (s) { if (s->fd>=0) disk_close(s->fd); free(s); }
}
/* Only accept whole external da disks and decimal partition names.
 * Exclude da0 (internal), aliases, and unrelated device classes. */
static int usb_node(const char *name)
{
    if (strncmp(name,"da",2) || name[2]<'1' || name[2]>'9') return 0;
    const char *p=name+3;
    while (*p>='0' && *p<='9') p++;
    if (!*p) return 1;
    if (*p!='p' && *p!='s' && *p!='x') return 0;
    p++;
    if (!*p) return 0;
    while (*p>='0' && *p<='9') p++;
    return !*p;
}

static Disk *connect_disk(Q serial,char *err,size_t cap)
{
    Disk *s=calloc(1,sizeof(*s));
    if (!s) { snprintf(err,cap,"USB reader allocation failed."); return NULL; }
    s->buf=(U *)(((uintptr_t)s->storage+4095)&~(uintptr_t)4095);
    int best=-1;
    char names[128][24], summary[88]="", path[512];
    int count=0, entries=0;
    const char *root="/dev", *image=NULL;
#ifdef PLAT_NULL_CONSOLE
    image=getenv("CINNAMONROLL_NTFS_IMAGE");
    root=getenv("CINNAMONROLL_NTFS_DEV");
    if (image) root=NULL;
#endif
    if (root) {
        DIR *dir=opendir(root);
        if (!dir) {
            snprintf(summary,sizeof(summary),"/dev unavailable (errno %d)",errno);
        } else {
            for (struct dirent *e; (e=readdir(dir))!=NULL;) {
                const char *name=e->d_name;
                if (name[0]=='.') continue;
                entries++;
                if (!usb_node(name) || strlen(name)>=sizeof(names[0])) continue;
                TRACE("NTFS visible: %s",name);
                if (count<128) strcpy(names[count++],name);
            }
            closedir(dir);
            snprintf(summary,sizeof(summary),"/dev %d entries. USB:",entries);
            if (!count) strcat(summary," none");
            for (int j=0;j<count;j++) {
                if (strlen(summary)+strlen(names[j])+5>=sizeof(summary)) {
                    strcat(summary," ...");
                    break;
                }
                strcat(summary," ");
                strcat(summary,names[j]);
            }
        }
        TRACE("NTFS %s",summary);
    }
    snprintf(err,cap,"N0: No USB path opened.");
    /* Enumerate first. Keep direct probes for systems without directory listing. */
    int attempts=image ? 1 : root ? count+7*25 : 0;
    for (int i=0;i<attempts;i++) {
        if (image) snprintf(path,sizeof(path),"%s",image);
        else if (i<count) snprintf(path,sizeof(path),"%s/%s",root,names[i]);
        else {
            int disk=1+(i-count)%7, part=(i-count)/7;
            char name[24];
            if (!part) snprintf(name,sizeof(name),"da%d",disk);
            else snprintf(name,sizeof(name),"da%d%c%d",disk,"pxs"[(part-1)/8],1+(part-1)%8);
            int seen=0;
            for (int j=0;j<count;j++) if (!strcmp(names[j],name)) seen=1;
            if (seen) continue;
            snprintf(path,sizeof(path),"%s/%s",root,name);
        }
        s->fd=disk_open(path);
        if (s->fd<0) {
            unsigned code=(unsigned)s->fd;
            if (i<count || (code!=0x80020002u && code!=(unsigned)-ENOENT)) {
                TRACE("NTFS %s open result=0x%08x",path,code);
                if (best<0) {
                    best=0;
                    snprintf(err,cap,"N1: Cannot open %s (0x%08x).",path,code);
                }
            }
            continue;
        }
        s->stage=1;
        s->io_error=0;
        s->alignment=512;
        if (probe(s,serial)) { TRACE("NTFS selected %s",path); return s; }
        if (s->stage==1) {
            s->alignment=4096;
            if (probe(s,serial)) return s;
        }
        TRACE("NTFS %s stage=%d sector=%u result=0x%08x",path,s->stage,s->sector_size,s->io_error);
        if (s->stage>best) {
            best=s->stage;
            if (best==1) snprintf(err,cap,"N2: %s opened, read failed (0x%08x).",path,(unsigned)s->io_error);
            if (best==2) snprintf(err,cap,"N3: %s readable. No NTFS signature found.",path);
            if (best==3) snprintf(err,cap,"N4: %s NTFS boot data unsupported. Sector %u.",path,s->sector_size);
            if (best==4) snprintf(err,cap,"N5: %s NTFS found. Cannot load file table (0x%08x).",path,(unsigned)s->io_error);
        }
        disk_close(s->fd);
    }
    size_t used=cap ? strlen(err) : 0;
    if (summary[0] && used<cap) snprintf(err+used,cap-used," %s",summary);
    free(s);
    return NULL;
}

static int filename(Disk *s,char *out,size_t cap)
{
    U *a=attribute(s,48);
    if (!a || a[8] || (w(s->rec+22)&2)) return 0;
    U *p=a+w(a+20);
    unsigned len=p[64];
    if (!len || 66+2*len>d(a+16) || (d(p+56)&0x4c06)) return 0;
    size_t j=0;
    for (unsigned i=0;i<len;i++) {
        unsigned c=w(p+66+i*2);
        if (c>=0xd800 && c<=0xdbff && i+1<len) {
            unsigned lo=w(p+66+(++i)*2);
            if (lo<0xdc00 || lo>0xdfff) return 0;
            c=65536+((c-0xd800)<<10)+(lo-0xdc00);
        }
        if ((c>=0xd800 && c<=0xdfff) || c<32 || c=='/' || j+4>=cap) return 0;
        if (c<128) out[j++]=c;
        else {
            int n=c<2048 ? 1 : c<65536 ? 2 : 3;
            out[j++]=(n==1?192:n==2?224:240)|(c>>(6*n));
            while (n--) out[j++]=128|((c>>(6*n))&63);
        }
    }
    out[j]=0;
    return 1;
}
static void uri_for(Disk *s,unsigned id,const char *name,char *uri,size_t cap)
{
    snprintf(uri,cap,"ntfs:%016llx/%u-%u/%s",(unsigned long long)s->serial,
             id,w(s->rec+16),name);
}

int ntfs_scan(NtfsVisit visit,char *error,size_t capacity)
{
    Disk *s=connect_disk(0,error,capacity);
    if (!s) return 0;
    const char *reason="USB scan allocation failed.";
    U *batch=malloc(BLOCK);
    if (!s || !batch) goto fail;
    Q end=s->mft.size/s->record;
    unsigned step=BLOCK/s->record;
    reason="NTFS read failed. Check the drive and refresh.";
    for (unsigned i=0;i<end && i<262144;i+=step) {
        unsigned count=end-i<step ? (unsigned)(end-i) : step;
        if (!fetch(s,&s->mft,(Q)i*s->record,batch,count*s->record)) goto fail;
        for (unsigned k=0;k<count;k++) {
            if (i+k<16) continue;
            memcpy(s->rec,batch+k*s->record,s->record);
            char name[300],uri[380];
            if (!unpack(s) || !filename(s,name,sizeof(name)) || !stream(s,&s->file)) continue;
            uri_for(s,i+k,name,uri,sizeof(uri));
            if (!visit(name,uri)) goto done;
        }
    }
done:
    free(batch);
    release(s);
    return 1;
fail:
    snprintf(error,capacity,"%s",reason);
    free(batch);
    release(s);
    return 0;
}
static int handles(const char *path) { return path && !strncmp(path,"ntfs:",5); }
static void *open_video(const char *path,char *err,size_t size)
{
    unsigned long long serial;
    unsigned id;
    char name[300],uri[380];
    Disk *s=NULL;
    if (sscanf(path,"ntfs:%16llx/%u-",&serial,&id)==2 && id>=16 && id<262144 &&
        (s=connect_disk(serial,err,size)) && fetch(s,&s->mft,(Q)id*s->record,s->rec,s->record) &&
        unpack(s) && filename(s,name,sizeof(name)) && stream(s,&s->file)) {
        uri_for(s,id,name,uri,sizeof(uri));
        if (!strcmp(uri,path)) return s;
    }
    release(s);
    snprintf(err,size,"NTFS file unavailable. Refresh Files and retry.");
    return NULL;
}
static int read_video(void *handle,U *out,int n)
{
    Disk *s=handle;
    if (n<0) return -1;
    if ((Q)n>s->file.size-s->pos) n=(int)(s->file.size-s->pos);
    if (!fetch(s,&s->file,s->pos,out,n)) return -1;
    s->pos+=n;
    return n;
}
static int64_t seek_video(void *handle,int64_t delta,int mode)
{
    Disk *s=handle;
    if (mode!=SEEK_SET && mode!=SEEK_CUR && mode!=SEEK_END) return -1;
    int64_t base=mode==SEEK_SET ? 0 : mode==SEEK_CUR ? s->pos : s->file.size;
    if (delta < -base || delta > (int64_t)s->file.size-base) return -1;
    return s->pos=base+delta;
}
static int64_t size_video(void *handle) { return ((Disk *)handle)->file.size; }
static void display(const char *path,char *out,size_t size)
{
    snprintf(out,size,"%s",path);
}
const PlayerFiles ntfs_files={handles,open_video,read_video,seek_video,size_video,release,display};

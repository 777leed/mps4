/* Explicit check and download. GoldHEN handles installation after exit. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include <sys/stat.h>
#include <errno.h>
#include <libavutil/sha.h>
#include <libavutil/mem.h>
#include "json.h"
#include "console.h"
#include "update.h"

#define LATEST "https://api.github.com/repos/777leed/mps4/releases/latest"
#define RELEASE "https://github.com/777leed/mps4/releases/download/v"
#define LIMIT (48u*1024u*1024u)
#ifndef UPDATE_DIR
#define UPDATE_DIR "/data/pkg"
#endif

typedef struct {
    char version[24], hash[65];
    int size;
} Package;

static pthread_mutex_t guard=PTHREAD_MUTEX_INITIALIZER;
static Package pending;
static int busy;
static char action[48]="Check";
static char info[180]="Check GitHub for a newer version of cinnamon.";

void update_status(char *label,char *detail)
{
    pthread_mutex_lock(&guard);
    strcpy(label,action);
    strcpy(detail,info);
    pthread_mutex_unlock(&guard);
}

static void status_locked(const char *label,const char *detail)
{
    snprintf(action,sizeof(action),"%s",label);
    snprintf(info,sizeof(info),"%s",detail);
}

static int version_number(const char *s)
{
    int v=0;
    if (!s) return -1;
    for (int i=0;i<3;i++) {
        size_t n=strspn(s,"0123456789");
        if (!n || n>3 || (n>1 && *s=='0')) return -1;
        v=v*1000+atoi(s);
        s+=n;
        if (i<2 && *s++!='.') return -1;
    }
    return *s?-1:v;
}

static int parse_release(const Json *root,Package *out)
{
    const char *tag=json_string(json_get(root,"tag_name"));
    if (!tag || tag[0]!='v' || version_number(tag+1)<0 ||
        json_bool(json_get(root,"draft"),1) || json_bool(json_get(root,"prerelease"),1)) return -1;
    if (version_number(tag+1)<=version_number(APP_VERSION)) return 0;
    const Json *assets=json_get(root,"assets");
    for(int i=0;i<json_count(assets);i++) {
        const Json *asset=json_at(assets,i);
        const char *name=json_string(json_get(asset,"name"));
        const char *hash=json_string(json_get(asset,"digest"));
        int size=json_int(json_get(asset,"size"),0);
        if (!name || strcmp(name,"cinnamon.pkg") || size<128 || size>LIMIT ||
            !hash || strncmp(hash,"sha256:",7) || strlen(hash+7)!=64 ||
            strspn(hash+7,"0123456789abcdef")!=64) continue;
        strcpy(out->version,tag+1);
        strcpy(out->hash,hash+7);
        out->size=size;
        return 1;
    }
    return -1;
}

static int verified(const Package *pkg,const char *bytes,size_t len)
{
    if (!bytes || len!=(size_t)pkg->size || len<100 || memcmp(bytes,"\x7f""CNT",4) ||
        memcmp(bytes+0x40,"IV0000-CINN00001_00-CINNAMONROLL0000",36)) return 0;
    struct AVSHA *ctx=av_sha_alloc();
    if (!ctx) return 0;
    uint8_t digest[32];
    if (av_sha_init(ctx,256)<0) { av_free(ctx); return 0; }
    av_sha_update(ctx,(const uint8_t *)bytes,len);
    av_sha_final(ctx,digest);
    av_free(ctx);
    char hex[65];
    for (int i=0;i<32;i++) snprintf(hex+2*i,3,"%02x",digest[i]);
    return !strcmp(hex,pkg->hash);
}

static int stage(const Package *pkg,const char *bytes,size_t len)
{
    if (mkdir(UPDATE_DIR,0777) && errno!=EEXIST) return 0;
    char path[256],tmp[272];
    snprintf(path,sizeof(path),UPDATE_DIR "/cinnamon-%s.pkg",pkg->version);
    snprintf(tmp,sizeof(tmp),"%s.part",path);
    remove(tmp);
    FILE *file=fopen(tmp,"wb");
    if (!file) return 0;
    int ok=fwrite(bytes,1,len,file)==len;
    if (fclose(file) || !ok || rename(tmp,path)) { remove(tmp); return 0; }
    return 1;
}

static int check_source(const char *url,Package *pkg,char *error)
{
    char *body=NULL;
    size_t len=0;
    if (plat_update_get(url,&body,&len,256*1024,error)) return -1;
    Json *root=body?json_parse(body,len):NULL;
    int result=root?parse_release(root,pkg):-1;
    if (result<0) strcpy(error,"Invalid release data");
    json_free(root);
    free(body);
    return result;
}

static void *worker(void *unused)
{
    (void)unused;
    char url[240],*body=NULL;
    size_t len=0;
    Package pkg=pending;
    int downloading=pkg.size>0;
    if (downloading) snprintf(url,sizeof(url),RELEASE "%s/cinnamon.pkg",pkg.version);
    else strcpy(url,LATEST);
    const char *message=NULL;
    int found=0;
    if (!plat_network_online()) message="Offline. Connect to the internet and try again.";
    char detail[180],first[64],second[64];
    if (!message && downloading) {
        if (plat_update_get(url,&body,&len,(size_t)pkg.size+1,first)) {
            snprintf(detail,sizeof(detail),"Download failed: %s",first);
            message=detail;
        } else if (!verified(&pkg,body,len)) message="Wrong package or checksum. Download discarded.";
        else if (!stage(&pkg,body,len)) message="Cannot save to /data/pkg. Check permissions and free space.";
    } else if (!message) {
        found=check_source(LATEST,&pkg,first);
        if (found<0) {
            found=check_source("https://github.com/777leed/mps4/releases/latest/download/update.json",&pkg,second);
            if (found<0) {
                snprintf(detail,sizeof(detail),"API: %s  /  Release: %s",first,second);
                message=detail;
            }
        }
    }
    free(body);
    pthread_mutex_lock(&guard);
    memset(&pending,0,sizeof(pending));
    if (message) status_locked("Retry",message);
    else if (downloading) {
        snprintf(info,sizeof(info),"Close cinnamon. In GoldHEN Package Installer select cinnamon-%s.pkg from /data/pkg.",pkg.version);
        strcpy(action,"Ready");
    } else if (found) {
        pending=pkg;
        snprintf(action,sizeof(action),"Download %s",pkg.version);
        snprintf(info,sizeof(info),"Press Cross to download %.1f MB. GoldHEN installs it after you close cinnamon.",pkg.size/1048576.0);
    } else status_locked("Up to date","You have the latest release. Press Cross to check again.");
    busy=0;
    pthread_mutex_unlock(&guard);
    return NULL;
}

void update_activate(void)
{
    pthread_mutex_lock(&guard);
    if (!busy) {
        pthread_t th;
        busy=1;
        if (pending.size) status_locked("Downloading...","Keep cinnamon open until verification finishes.");
        else status_locked("Checking...","Looking for a stable release on GitHub.");
        if (!pthread_create(&th,NULL,worker,NULL)) pthread_detach(th);
        else { busy=0; status_locked("Retry","Could not start the updater."); }
    }
    pthread_mutex_unlock(&guard);
}

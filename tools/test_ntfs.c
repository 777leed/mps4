#include "ntfs_ro.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static char uri[380];
static int visit(const char *name,const char *path)
{
    if (!strcmp(name,"sample.mkv")) snprintf(uri,sizeof(uri),"%s",path);
    return 1;
}
int main(void)
{
    char err[200];
    assert(ntfs_scan(visit,err,sizeof(err)) && uri[0]);
    void *h=ntfs_files.open(uri,err,sizeof(err));
    assert(h && ntfs_files.size(h)==131072);
    unsigned char b[70001];
    assert(ntfs_files.seek(h,505,SEEK_SET)==505);
    assert(ntfs_files.read(h,b,sizeof(b))==sizeof(b));
    for (unsigned i=0;i<sizeof(b);i++) assert(b[i]==(unsigned char)(505+i));
    assert(ntfs_files.seek(h,-2,SEEK_END)==131070);
    assert(ntfs_files.read(h,b,4)==2 && b[0]==254 && b[1]==255);
    assert(ntfs_files.read(h,b,1)==0);
    assert(ntfs_files.seek(h,1,SEEK_CUR)==-1);
    assert(ntfs_files.seek(h,0,SEEK_SET)==0);
    ntfs_files.close(h);
    uri[strlen(uri)-1]='x';
    assert(!ntfs_files.open(uri,err,sizeof(err)));
    puts("NTFS read and seek OK");
}

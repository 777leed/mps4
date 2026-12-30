#ifndef CINNAMON_NTFS_RO_H
#define CINNAMON_NTFS_RO_H
#include "player.h"
extern const PlayerFiles ntfs_files;
typedef int (*NtfsVisit)(const char *name, const char *uri);
int ntfs_scan(NtfsVisit visit, char *error, size_t capacity);
#endif

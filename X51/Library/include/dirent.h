#ifndef X51_DIRENT_H
#define X51_DIRENT_H
#include "X51System.h"
struct dirent { uint32_t d_ino; uint32_t d_type; char d_name[116]; };
typedef struct X51OpenDirectory DIR;
DIR *opendir(const char *path);
struct dirent *readdir(DIR *directory);
int closedir(DIR *directory);
#endif

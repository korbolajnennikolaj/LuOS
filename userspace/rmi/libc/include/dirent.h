// SPDX-License-Identifier: MIT
#ifndef LUOS_RMI_DIRENT_H
#define LUOS_RMI_DIRENT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct rmi_directory DIR;
struct dirent {
    uint64_t d_ino;
    int64_t d_off;
    uint16_t d_reclen;
    unsigned char d_type;
    char d_name[256];
};
#define DT_UNKNOWN 0
#define DT_FIFO 1
#define DT_CHR 2
#define DT_DIR 4
#define DT_BLK 6
#define DT_REG 8
#define DT_LNK 10
#define DT_SOCK 12
DIR *opendir(const char *);
DIR *fdopendir(int);
int dirfd(DIR *);
struct dirent *readdir(DIR *);
int closedir(DIR *);
#ifdef __cplusplus
}
#endif
#endif

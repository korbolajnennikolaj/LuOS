// SPDX-License-Identifier: MIT
#ifndef RMI_SYS_MMAN_H
#define RMI_SYS_MMAN_H
#include <stddef.h>
#include <unistd.h>
#ifdef __cplusplus
extern "C" {
#endif
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON MAP_ANONYMOUS
#define MAP_NORESERVE 0x4000
#define MAP_STACK 0x20000
#define MAP_FAILED ((void*)-1)
#define MREMAP_MAYMOVE 1
#define MREMAP_FIXED 2
/* Native private anonymous RW mappings only. Other profiles and executable
 * mappings are rejected. No Linux syscall or implicit file mapping. */
void *mmap(void *,size_t,int,int,int,off_t);
void *mmap64(void *,size_t,int,int,int,off_t);
int munmap(void *,size_t);
void *mremap(void *,size_t,size_t,int,...);
#ifdef __cplusplus
}
#endif
#endif

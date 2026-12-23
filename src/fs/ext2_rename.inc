/* SPDX-License-Identifier: MIT
 * Namespace transactions hold the normal volume lock. Metadata updates stage
 * in private buffers. Readers see either namespace, never the intermediate
 * two-name or no-name states. This is not an on-disk crash journal. */
#include "kernel/proc/syscall.h"

static uint32_t ext2_now(void) {
    uint64_t sec=sys_realtime_ns()/1000000000ULL;
    return sec>UINT32_MAX ? UINT32_MAX : (uint32_t)sec;
}

struct rename_block {
    struct rename_block *next;
    uint64_t lba;
    bool attempted;
    unsigned char bytes[]; /* original image followed by its staged image */
};

struct rename_io {
    block_device proxy;
    block_device *disk;
    struct rename_block *blocks;
    uint32_t size, sectors;
    int error;
};

static struct rename_block *rename_block_at(struct rename_io *io, uint64_t lba) {
    for (struct rename_block *b = io->blocks; b; b = b->next)
        if (b->lba == lba) return b;
    return NULL;
}

static int rename_read(block_device *dev, uint64_t lba, uint32_t count, void *buf) {
    struct rename_io *io = dev->priv;
    if (count != io->sectors || lba % count || lba > dev->sector_count ||
        count > dev->sector_count-lba) { io->error = FS_ERR_CORRUPT; return -1; }
    struct rename_block *b = rename_block_at(io, lba);
    if (b) memcpy(buf, b->bytes + io->size, io->size);
    else if (io->disk->read_sectors(io->disk, lba, count, buf)) {
        io->error = FS_ERR_IO;
        return -1;
    }
    return 0;
}

static int rename_write(block_device *dev, uint64_t lba, uint32_t count, void *buf) {
    struct rename_io *io = dev->priv;
    if (count != io->sectors || lba % count || lba > dev->sector_count ||
        count > dev->sector_count-lba) { io->error = FS_ERR_CORRUPT; return -1; }
    struct rename_block *b = rename_block_at(io,lba);
    if (!b) {
        b = kmalloc(sizeof(*b) + 2u*io->size);
        if (!b) { io->error = FS_ERR_NOMEM; return -1; }
        if (io->disk->read_sectors(io->disk, lba, count, b->bytes)) {
            kfree(b); io->error = FS_ERR_IO; return -1;
        }
        b->lba = lba; b->attempted = false;
        b->next = io->blocks; io->blocks = b;
    }
    memcpy(b->bytes + io->size, buf, io->size);
    return 0;
}

static int rename_finish(struct rename_io *io, int result) {
    if (io->error) result = io->error;
    if (!result) {
        for (struct rename_block *b = io->blocks; b; b = b->next) {
            b->attempted = true;
            if (io->disk->write_sectors(io->disk,b->lba,io->sectors,b->bytes+io->size)) {
                result = FS_ERR_IO;
                break;
            }
        }
        if (result) {
            for (struct rename_block *b = io->blocks; b && b->attempted; b = b->next) {
                if (io->disk->write_sectors(io->disk,b->lba,io->sectors,b->bytes))
                    LOG_ERROR("%s: rename rollback failed at LBA %llu; filesystem check required",
                              io->disk->name, (unsigned long long)b->lba);
            }
        }
    }
    while (io->blocks) {
        struct rename_block *b = io->blocks;
        io->blocks = b->next;
        kfree(b);
    }
    return result;
}

static bool inode_is_open(ext2_fs_t *fs, uint32_t ino) {
    for (ext2_file_t *f = fs->files; f; f = f->next) if (f->ino == ino) return true;
    for (ext2_diriter_t *d = fs->dirs; d; d = d->next) if (d->ino == ino) return true;
    return false;
}

/* Release the block tree by pointer, including sparse and indirect tables.
 * A replacement touches allocation metadata, not copies of file contents. */
static int destroy_tree(ext2_fs_t *fs, uint32_t block, unsigned depth) {
    if (!block) return FS_OK;
    if (depth) {
        uint32_t *p = kmalloc(fs->block_size);
        if (!p) return FS_ERR_NOMEM;
        int r = read_block(fs, block, p);
        for (unsigned i = 0; !r && i < fs->block_size/sizeof(*p); ++i)
            if (p[i]) r = destroy_tree(fs, p[i], depth-1);
        kfree(p);
        if (r) return r;
    }
    return free_block(fs, block);
}

static int destroy_unlinked(ext2_fs_t *fs, uint32_t ino, ext2_inode_t *raw) {
    if (raw->i_links_count || inode_is_open(fs, ino)) return write_inode(fs,ino,raw);
    if (raw->i_file_acl) return FS_ERR_NOSUPP;
    for (unsigned i = 0; i < EXT2_N_BLOCKS; i++) {
        int r = destroy_tree(fs,raw->i_block[i],i < EXT2_NDIR_BLOCKS ? 0 : i-EXT2_NDIR_BLOCKS+1);
        if (r) return r;
    }
    bool dir = (raw->i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR;
    memset(raw->i_block, 0, sizeof(raw->i_block));
    inode_set_size(raw,0); raw->i_blocks_lo=0; raw->i_dtime=ext2_now();
    int r = write_inode(fs,ino,raw);
    return r ? r : free_inode(fs,ino,dir);
}

static int change_entry(ext2_fs_t *fs, ext2_inode_t *dir, const char *name, size_t n,
                        uint32_t old, uint32_t newino, uint8_t newtype) {
    uint32_t found, off;
    uint64_t block;
    int r = dir_lookup(fs,dir,name,n,&found,&block,&off);
    if (r || old != found) return r ? r : FS_ERR_CORRUPT;
    if ((r=read_block(fs,block,fs->scratch))) return r;
    ext2_dirent_t *de=(void *)(fs->scratch+off);
    de->inode=newino;
    de->file_type=fs->has_filetype ? newtype : EXT2_FT_UNKNOWN;
    return write_block(fs,block,fs->scratch);
}

static int ext2_stage_rename(ext2_fs_t *fs, const char *from, const char *to) {
    fs_path_parts_t ap,bp;
    const char *a,*b;
    size_t an,bn;
    uint32_t pa,pb,src,dst=0;
    ext2_inode_t ad,bd,s,d;
    int r=resolve_parent(fs,from,&ap,&pa,&ad,&a,&an);
    if (r) return r;
    if ((r=resolve_parent(fs,to,&bp,&pb,&bd,&b,&bn))) return r;
    if (!an || !bn || an>FS_MAX_NAME || bn>FS_MAX_NAME || !strcmp(a,".") || !strcmp(a,"..") ||
        !strcmp(b,".") || !strcmp(b,"..")) return FS_ERR_PARAM;
    if ((r=dir_lookup(fs,&ad,a,an,&src,NULL,NULL)) || (r=read_inode(fs,src,&s))) return r;
    r=dir_lookup(fs,&bd,b,bn,&dst,NULL,NULL);
    if (r && r!=FS_ERR_NOENT) return r;
    if (!r && src==dst) return FS_OK;
    bool isdir=(s.i_mode & EXT2_S_IFMT)==EXT2_S_IFDIR;
    if (!isdir && (s.i_mode & EXT2_S_IFMT)!=EXT2_S_IFREG) return FS_ERR_NOSUPP;
    /* An indexed directory needs its hash index updated as well. */
    if ((ad.i_flags|bd.i_flags) & 0x1000u) return FS_ERR_NOSUPP;
    if (dst) {
        if ((r=read_inode(fs,dst,&d))) return r;
        if ((d.i_mode & EXT2_S_IFMT)==EXT2_S_IFDIR) {
            if (!isdir) return FS_ERR_ISDIR;
            if ((r=dir_is_empty(fs,&d))) return r;
            if (d.i_links_count!=2) return FS_ERR_CORRUPT;
        } else {
            if (isdir) return FS_ERR_NOTDIR;
            if ((d.i_mode & EXT2_S_IFMT)!=EXT2_S_IFREG) return FS_ERR_NOSUPP;
            if (!d.i_links_count) return FS_ERR_CORRUPT;
        }
        if (d.i_file_acl) return FS_ERR_NOSUPP;
    }
    if (isdir && pa!=pb) {
        /* Follow on-disk parent links; a path prefix check misses aliases. */
        ext2_inode_t ancestor=bd;
        uint32_t cur=pb, steps=0;
        for (;;) {
            if (cur==src) return FS_ERR_PARAM;
            if (cur==EXT2_ROOT_INO) break;
            if (++steps>fs->sb.s_inodes_count) return FS_ERR_CORRUPT;
            if ((r=dir_lookup(fs,&ancestor,"..",2,&cur,NULL,NULL)) ||
                (r=read_inode(fs,cur,&ancestor))) return r;
            if ((ancestor.i_mode&EXT2_S_IFMT)!=EXT2_S_IFDIR) return FS_ERR_CORRUPT;
        }
        if (ad.i_links_count < 2 || (!dst && bd.i_links_count==UINT16_MAX)) return FS_ERR_PARAM;
    }
    uint8_t ft=isdir ? EXT2_FT_DIR : EXT2_FT_REG_FILE;
    if (dst) r=change_entry(fs,&bd,b,bn,dst,src,ft);
    else r=dir_first_free(fs,pb,&bd,b,bn,src,fs->has_filetype ? ft : EXT2_FT_UNKNOWN);
    if (r) return r;
    if ((r=dir_remove_entry(fs,pa==pb ? &bd : &ad,a,an))) return r;
    uint32_t now=ext2_now();
    if (isdir && pa!=pb) {
        if ((r=change_entry(fs,&s,"..",2,pa,pb,EXT2_FT_DIR))) return r;
        ad.i_links_count--;
        if (!dst) ++bd.i_links_count;
    } else if (isdir && dst) {
        if (bd.i_links_count<2) return FS_ERR_CORRUPT;
        --bd.i_links_count;
    }
    s.i_ctime=now;
    if ((r=write_inode(fs,src,&s))) return r;
    if (pa!=pb) {
        ad.i_ctime=ad.i_mtime=now;
        if ((r=write_inode(fs,pa,&ad))) return r;
    }
    bd.i_ctime=bd.i_mtime=now;
    if ((r=write_inode(fs,pb,&bd))) return r;
    if (!dst) return FS_OK;
    d.i_ctime=now;
    d.i_links_count=isdir ? 0 : d.i_links_count-1;
    return destroy_unlinked(fs,dst,&d);
}

static void begin_rename_io(struct rename_io *io, ext2_fs_t *copy, ext2_fs_t *fs) {
    *io = (struct rename_io){.disk=fs->dev,.size=fs->block_size,.sectors=fs->sectors_per_block};
    io->proxy = *fs->dev;
    io->proxy.priv = io;
    io->proxy.read_sectors = rename_read;
    io->proxy.write_sectors = rename_write;
    *copy = *fs;
    copy->dev = &io->proxy;
}

static int ext2_op_rename(fs_t *root,const char *from,const char *to) {
    ext2_fs_t *fs=root->priv, copy;
    struct rename_io io;
    begin_rename_io(&io,&copy,fs);
    int r=rename_finish(&io,ext2_stage_rename(&copy,from,to));
    if (!r) {
        fs->sb=copy.sb;
        for (ext2_diriter_t *it=fs->dirs; it; it=it->next) it->loaded_lblk=UINT32_MAX;
    }
    return r;
}

static int ext2_last_close(ext2_fs_t *fs, uint32_t ino) {
    ext2_inode_t raw;
    int r=read_inode(fs,ino,&raw);
    if (r || raw.i_links_count || inode_is_open(fs,ino)) return r;
    ext2_fs_t copy;
    struct rename_io io;
    begin_rename_io(&io,&copy,fs);
    r=rename_finish(&io,destroy_unlinked(&copy,ino,&raw));
    if (!r) fs->sb=copy.sb;
    return r;
}

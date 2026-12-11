#include <sobi/vfs.h>
#include <sobi/sobifs.h>
#include <sobi/block.h>
#include <sobi/kheap.h>
#include <sobi/string.h>
#include <sobi/log.h>

struct disk_node {
    char path[VFS_PATH_MAX];
};

static struct vfs_vnode *disk_root;
static struct sobifs_dev disk_dev;
static bool disk_up;

static int blk0_read(void *ctx, uint64_t lba, void *buf, uint32_t n)
{
    (void)ctx;
    return blk_read(0, lba, buf, n);
}

static int blk0_write(void *ctx, uint64_t lba, const void *buf, uint32_t n)
{
    (void)ctx;
    return blk_write(0, lba, buf, n);
}

static void join_path(char *dst, const char *base, const char *name)
{
    size_t n = 0;
    if (base[0] && !(base[0] == '/' && base[1] == 0)) {
        while (base[n] && n + 2 < VFS_PATH_MAX) {
            dst[n] = base[n];
            n++;
        }
        if (n && dst[n - 1] != '/')
            dst[n++] = '/';
    } else {
        dst[n++] = '/';
    }
    while (*name && n + 1 < VFS_PATH_MAX)
        dst[n++] = *name++;
    dst[n] = 0;
}

static void disk_drop(struct vfs_vnode *vn)
{
    kfree(vn->data);
    kfree(vn);
}

static struct vfs_vnode *disk_make(const char *path, bool dir)
{
    struct vfs_vnode *vn = kzalloc(sizeof(*vn));
    struct disk_node *n = kzalloc(sizeof(*n));
    if (!vn || !n)
        return NULL;
    size_t i = 0;
    while (path[i] && i + 1 < VFS_PATH_MAX) {
        n->path[i] = path[i];
        i++;
    }
    n->path[i] = 0;
    vn->ops = NULL; /* filled below */
    vn->data = n;
    vn->flags = dir ? VFS_VN_DIR : 0;
    vn->ref = 1;
    vn->drop = disk_drop;
    return vn;
}

static const struct vfs_vnode_ops disk_ops;

static struct vfs_vnode *disk_wrap(const char *path, bool dir)
{
    struct vfs_vnode *vn = disk_make(path, dir);
    if (vn)
        vn->ops = &disk_ops;
    return vn;
}

static int disk_lookup(struct vfs_vnode *dir, const char *name, struct vfs_vnode **out)
{
    struct disk_node *n = dir->data;
    char path[VFS_PATH_MAX];
    struct vfs_stat st;
    if (strcmp(name, ".") == 0) {
        dir->ref++;
        *out = dir;
        return 0;
    }
    if (strcmp(name, "..") == 0) {
        *out = disk_root;
        disk_root->ref++;
        return 0;
    }
    join_path(path, n->path, name);
    int rc = sobifs_stat_path(path, &st);
    if (rc)
        return rc;
    *out = disk_wrap(path, (st.mode & VFS_S_IFDIR) != 0);
    return *out ? 0 : -ENOMEM;
}

static int disk_read(struct vfs_vnode *vn, void *buf, size_t len, uint64_t off, size_t *nout)
{
    struct disk_node *n = vn->data;
    int rc = sobifs_read(n->path, off, buf, (uint32_t)len);
    if (rc < 0)
        return rc;
    *nout = (size_t)rc;
    return 0;
}

static int disk_write(struct vfs_vnode *vn, const void *buf, size_t len, uint64_t off, size_t *nout)
{
    struct disk_node *n = vn->data;
    int rc = sobifs_write(n->path, off, buf, (uint32_t)len);
    if (rc < 0)
        return rc;
    *nout = (size_t)rc;
    sobifs_sync();
    blk_sync(0);
    return 0;
}

static int disk_readdir(struct vfs_vnode *dir, uint64_t index, struct vfs_dirent *out)
{
    struct disk_node *n = dir->data;
    return sobifs_readdir_path(n->path, index, out);
}

static int disk_stat(struct vfs_vnode *vn, struct vfs_stat *st)
{
    struct disk_node *n = vn->data;
    return sobifs_stat_path(n->path, st);
}

static int disk_create(struct vfs_vnode *dir, const char *name, struct vfs_vnode **out)
{
    struct disk_node *n = dir->data;
    char path[VFS_PATH_MAX];
    join_path(path, n->path, name);
    int rc = sobifs_create(path);
    if (rc)
        return rc;
    *out = disk_wrap(path, false);
    return *out ? 0 : -ENOMEM;
}

static int disk_unlink(struct vfs_vnode *dir, const char *name)
{
    struct disk_node *n = dir->data;
    char path[VFS_PATH_MAX];
    join_path(path, n->path, name);
    int rc = sobifs_unlink(path);
    if (rc == 0) {
        sobifs_sync();
        blk_sync(0);
    }
    return rc;
}

static int disk_mkdir(struct vfs_vnode *dir, const char *name, struct vfs_vnode **out)
{
    struct disk_node *n = dir->data;
    char path[VFS_PATH_MAX];
    join_path(path, n->path, name);
    int rc = sobifs_mkdir(path);
    if (rc)
        return rc;
    *out = disk_wrap(path, true);
    if (*out)
        sobifs_sync();
    return *out ? 0 : -ENOMEM;
}

static const struct vfs_vnode_ops disk_ops = {
    disk_lookup, disk_read, disk_write, disk_readdir, disk_stat, disk_create, disk_unlink, disk_mkdir,
};

void vfs_mount_disk(void)
{
    uint8_t super[SOBIFS_BLOCK];
    if (disk_up)
        return;
    if (block_init() < 1)
        return;
    disk_dev.read = blk0_read;
    disk_dev.write = blk0_write;
    disk_dev.ctx = NULL;
    disk_dev.nsectors = blk_capacity(0);
    if (blk_read(0, 0, super, SOBIFS_SECTORS_PER_BLOCK) != 0)
        return;
    sobifs_attach(&disk_dev);
    if (sobifs_rd32(super) != SOBIFS_MAGIC) {
        if (sobifs_format(&disk_dev) != 0) {
            pr_info("vfs", "sobifs format failed");
            return;
        }
    }
    if (sobifs_mount(&disk_dev) != 0) {
        pr_info("vfs", "sobifs mount failed");
        return;
    }
    disk_root = disk_wrap("/", true);
    if (!disk_root)
        return;
    disk_root->drop = NULL;
    vfs_bind("disk", disk_root);
    disk_up = true;
    pr_info("vfs", "sobifs mounted at /disk (%lu sectors)", disk_dev.nsectors);
}

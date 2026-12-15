/* PhysicsFS 3.2 platform adapter for directory mounts on a PPU.
 * The PS3 has no Unix home, pwd database or scalar pthread handle. */
#define __PHYSICSFS_INTERNAL__
#include "physfs_internal.h"
#include <sys/file.h>
#include <sys/lv2errno.h>
#include <sys/mutex.h>
#include <sys/thread.h>
#include <sys/stat.h>
#include <stdint.h>
#ifdef BARONY_PS3_CONTENT_INDEX
#include "content/index.h"
#endif

#ifdef BARONY_PS3_DEBUG_PROFILE
#define PROFILE "/app_home/profile/"
#else
#define PROFILE "/savedata/BNYPS3001/"
#endif
typedef struct { s32 fd; int writable; uint32_t indexedLength; } Stream;

static PHYSFS_ErrorCode fsError(s32 rc)
{
    switch (lv2error(rc)) {
        case ENOENT: return PHYSFS_ERR_NOT_FOUND;
        case ENOTDIR: return PHYSFS_ERR_NOT_FOUND;
        case EACCES: return PHYSFS_ERR_PERMISSION;
        case EROFS: return PHYSFS_ERR_READ_ONLY;
        case ENOSPC: return PHYSFS_ERR_NO_SPACE;
        case ENOMEM: return PHYSFS_ERR_OUT_OF_MEMORY;
        case ENOTEMPTY: return PHYSFS_ERR_DIR_NOT_EMPTY;
        case EISDIR: return PHYSFS_ERR_NOT_A_FILE;
        default: return PHYSFS_ERR_IO;
    }
}

static int writablePath(const char* name)
{
#ifndef BARONY_PS3_DEBUG_PROFILE
    (void)name;
    return 0; /* Standalone writes require the savedata API. */
#else
    return strncmp(name, PROFILE, sizeof(PROFILE)-1)==0 &&
        !strstr(name, "/..") && !strchr(name, '\\');
#endif
}

static int checked(s32 rc)
{
    if (rc) PHYSFS_setErrorCode(fsError(rc));
    return rc==0;
}

static char* dupDir(const char* path)
{
    char* p = allocator.Malloc(strlen(path)+1);
    if (p) strcpy(p, path);
    else PHYSFS_setErrorCode(PHYSFS_ERR_OUT_OF_MEMORY);
    return p;
}

int __PHYSFS_platformInit(void) { return 1; }
void __PHYSFS_platformDeinit(void) {}
void __PHYSFS_platformDetectAvailableCDs(PHYSFS_StringCallback cb, void* data)
{
    (void)cb;
    (void)data;
}
char* __PHYSFS_platformCalcBaseDir(const char* arg) {
    (void)arg;
#ifdef BARONY_PS3_DEBUG_PROFILE
    return dupDir("/app_home/");
#else
    return dupDir("/dev_hdd0/game/BNYPS3001/USRDIR/");
#endif
}
char* __PHYSFS_platformCalcUserDir(void) { return dupDir(PROFILE); }
char* __PHYSFS_platformCalcPrefDir(const char* org, const char* app)
{
    (void)org;
    (void)app;
    return dupDir(PROFILE);
}

static Stream* openStream(const char* name, int flags)
{
    if (flags != SYS_O_RDONLY && !writablePath(name))
        BAIL(PHYSFS_ERR_READ_ONLY, NULL);
    uint32_t length = UINT32_MAX;
#ifdef BARONY_PS3_CONTENT_INDEX
    char resolved[1024];
    if (flags == SYS_O_RDONLY) {
        const enum BaronyPath type = barony_lookup(name, resolved, sizeof(resolved), &length);
        if (type == BARONY_MISSING) BAIL(PHYSFS_ERR_NOT_FOUND, NULL);
        if (type == BARONY_DIRECTORY) BAIL(PHYSFS_ERR_NOT_A_FILE, NULL);
        if (type == BARONY_FILE) name = resolved;
    }
#endif
    Stream* s = allocator.Malloc(sizeof(Stream));
    if (!s) BAIL(PHYSFS_ERR_OUT_OF_MEMORY, NULL);
    if (!checked(sysLv2FsOpen(name, flags, &s->fd, 0600, NULL, 0))) {
        allocator.Free(s);
        return NULL;
    }
    s->writable = flags != SYS_O_RDONLY;
    s->indexedLength = length;
    return s;
}

void* __PHYSFS_platformOpenRead(const char* name) { return openStream(name, SYS_O_RDONLY); }
void* __PHYSFS_platformOpenWrite(const char* name) {
    return openStream(name, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC);
}
void* __PHYSFS_platformOpenAppend(const char* name) {
    return openStream(name, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_APPEND);
}
void __PHYSFS_platformClose(void* handle) {
    checked(sysLv2FsClose(((Stream*)handle)->fd));
    allocator.Free(handle);
}
PHYSFS_sint64 __PHYSFS_platformRead(void* handle, void* buf, PHYSFS_uint64 size) {
    u64 n = 0;
    if (!checked(sysLv2FsRead(((Stream*)handle)->fd,buf,size,&n))) return -1;
    return (PHYSFS_sint64)n;
}
PHYSFS_sint64 __PHYSFS_platformWrite(void* handle, const void* buf, PHYSFS_uint64 size) {
    u64 n = 0;
    if (!checked(sysLv2FsWrite(((Stream*)handle)->fd,buf,size,&n))) return -1;
    return (PHYSFS_sint64)n;
}
int __PHYSFS_platformSeek(void* handle, PHYSFS_uint64 pos) {
    u64 offset;
    if (pos > INT64_MAX) BAIL(PHYSFS_ERR_INVALID_ARGUMENT, 0);
    return checked(sysLv2FsLSeek64(((Stream*)handle)->fd,pos,SEEK_SET,&offset));
}
PHYSFS_sint64 __PHYSFS_platformTell(void* handle) {
    u64 offset;
    if (!checked(sysLv2FsLSeek64(((Stream*)handle)->fd,0,SEEK_CUR,&offset))) return -1;
    return (PHYSFS_sint64)offset;
}
PHYSFS_sint64 __PHYSFS_platformFileLength(void* handle) {
    sysFSStat attr;
    if (((Stream*)handle)->indexedLength != UINT32_MAX)
        return ((Stream*)handle)->indexedLength;
    if (!checked(sysLv2FsFStat(((Stream*)handle)->fd,&attr))) return -1;
    return (PHYSFS_sint64)attr.st_size;
}
int __PHYSFS_platformFlush(void* handle) {
    Stream* s = handle;
    return !s->writable || checked(sysLv2FsFsync(s->fd));
}
int __PHYSFS_platformStat(const char* path, PHYSFS_Stat* info, const int follow) {
    sysFSStat attr;
    (void)follow;
#ifdef BARONY_PS3_CONTENT_INDEX
    uint32_t bytes;
    const enum BaronyPath type = barony_lookup(path, NULL, 0, &bytes);
    if (type == BARONY_MISSING) BAIL(PHYSFS_ERR_NOT_FOUND, 0);
    if (type != BARONY_OUTSIDE) {
        info->filetype = type == BARONY_DIRECTORY ? PHYSFS_FILETYPE_DIRECTORY : PHYSFS_FILETYPE_REGULAR;
        info->filesize = type == BARONY_FILE ? (PHYSFS_sint64)bytes : -1;
        info->modtime = info->createtime = info->accesstime = -1;
        info->readonly = 1;
        return 1;
    }
#endif
    if (!checked(sysLv2FsStat(path,&attr))) return 0;
    info->filetype = S_ISDIR(attr.st_mode) ? PHYSFS_FILETYPE_DIRECTORY :
        S_ISREG(attr.st_mode) ? PHYSFS_FILETYPE_REGULAR : PHYSFS_FILETYPE_OTHER;
    info->filesize = S_ISREG(attr.st_mode) ? (PHYSFS_sint64)attr.st_size : -1;
    info->modtime = attr.st_mtime;
    info->createtime = attr.st_ctime;
    info->accesstime = attr.st_atime;
    info->readonly = !writablePath(path);
    return 1;
}

PHYSFS_EnumerateCallbackResult __PHYSFS_platformEnumerate(const char* path,
        PHYSFS_EnumerateCallback callback, const char* orig, void* data)
{
    PHYSFS_EnumerateCallbackResult result = PHYSFS_ENUM_OK;
    s32 fd;
#ifdef BARONY_PS3_CONTENT_INDEX
    char resolved[1024];
    const enum BaronyPath type = barony_lookup(path, resolved, sizeof(resolved), NULL);
    if (type == BARONY_MISSING || type == BARONY_FILE)
        BAIL(PHYSFS_ERR_NOT_FOUND, PHYSFS_ENUM_ERROR);
    if (type == BARONY_DIRECTORY) path = resolved;
    const size_t prefix = type == BARONY_DIRECTORY ? strlen(resolved) : 0;
#endif
    if (!checked(sysLv2FsOpenDir(path,&fd))) return PHYSFS_ENUM_ERROR;
    while (result==PHYSFS_ENUM_OK) {
        sysFSDirent entry;
        u64 n = 0;
        if (!checked(sysLv2FsReadDir(fd,&entry,&n))) {
            result=PHYSFS_ENUM_ERROR;
            break;
        }
        if (!n) break;
        entry.d_name[entry.d_namlen] = 0;
        if (!strcmp(entry.d_name,".") || !strcmp(entry.d_name,"..")) continue;
#ifdef BARONY_PS3_CONTENT_INDEX
        /* Unfiltered Steam folders may include desktop caches and scores.
         * Enumerate only the same content visible to stat and openStream. */
        if (type == BARONY_DIRECTORY) {
            const size_t length = entry.d_namlen;
            if (prefix + length + 2 > sizeof(resolved)) continue;
            resolved[prefix] = '/';
            memcpy(resolved + prefix + 1, entry.d_name, length + 1);
            if (barony_lookup(resolved, NULL, 0, NULL) == BARONY_MISSING) continue;
        }
#endif
        result=callback(data,orig,entry.d_name);
        if (result==PHYSFS_ENUM_ERROR) PHYSFS_setErrorCode(PHYSFS_ERR_APP_CALLBACK);
    }
    sysLv2FsCloseDir(fd);
    return result;
}

int __PHYSFS_platformMkDir(const char* name) {
    if (!writablePath(name)) BAIL(PHYSFS_ERR_READ_ONLY, 0);
    return checked(sysLv2FsMkdir(name,0700));
}
int __PHYSFS_platformDelete(const char* name) {
    sysFSStat attr;
    if (!writablePath(name)) BAIL(PHYSFS_ERR_READ_ONLY, 0);
    if (!checked(sysLv2FsStat(name,&attr))) return 0;
    return checked(S_ISDIR(attr.st_mode) ? sysLv2FsRmdir(name) : sysLv2FsUnlink(name));
}

void* __PHYSFS_platformGetThreadID(void) {
    sys_ppu_thread_t tid = 0;
    sysThreadGetId(&tid);
    return (void*)(uintptr_t)tid;
}
void* __PHYSFS_platformCreateMutex(void) {
    sys_mutex_attr_t attr = {0};
    sysMutexAttrInitialize(attr);
    attr.attr_recursive=SYS_MUTEX_ATTR_RECURSIVE;
    sys_mutex_t* m=allocator.Malloc(sizeof(*m));
    if (m && sysMutexCreate(m,&attr)) {
        allocator.Free(m);
        return NULL;
    }
    return m;
}
void __PHYSFS_platformDestroyMutex(void* m) {
    sysMutexDestroy(*(sys_mutex_t*)m);
    allocator.Free(m);
}
int __PHYSFS_platformGrabMutex(void* m) { return sysMutexLock(*(sys_mutex_t*)m,0)==0; }
void __PHYSFS_platformReleaseMutex(void* m) { sysMutexUnlock(*(sys_mutex_t*)m); }

// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.

#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The Blood caller validates the offer and digest. Keep all filesystem
// operations relative to open directories. Publish returns -1 only for
// an ordinary collision, 0 for failure and 1 for success.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <shlobj.h>
#include <wtsapi32.h>

NTSYSAPI NTSTATUS NTAPI NtSetInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID,
                                             ULONG, FILE_INFORMATION_CLASS);

typedef HANDLE Dir;
typedef HANDLE Output;
#define drop CloseHandle

static WCHAR *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (!n || n > 32767) return NULL;
    WCHAR *w = malloc(n * sizeof(*w));
    if (w && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n)) {
        free(w);
        return NULL;
    }
    return w;
}

static int plain(HANDLE h) {
    BY_HANDLE_FILE_INFORMATION info;
    return GetFileInformationByHandle(h, &info) &&
           !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

static HANDLE relative(Dir dir, const char *leaf, ULONG mode, ULONG flags, DWORD access) {
    WCHAR *w = wide(leaf);
    if (!w) return NULL;
    USHORT len = (USHORT)(2 * wcslen(w));
    UNICODE_STRING name = {len, len, w};
    OBJECT_ATTRIBUTES attr = {sizeof(attr), dir, &name, OBJ_CASE_INSENSITIVE, NULL, NULL};
    IO_STATUS_BLOCK io;
    HANDLE h;
    ULONG share = FILE_SHARE_READ | FILE_SHARE_WRITE;
    if (!(flags & FILE_DIRECTORY_FILE)) share |= FILE_SHARE_DELETE;
    if (access & DELETE) share = FILE_SHARE_READ;
    NTSTATUS rc = NtCreateFile(&h, access | SYNCHRONIZE, &attr, &io, NULL,
        FILE_ATTRIBUTE_NORMAL, share, mode,
        flags | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    free(w);
    if (rc < 0) return NULL;
    if (mode != FILE_CREATE && !plain(h)) { CloseHandle(h); return NULL; }
    return h;
}

static Dir child(Dir d, const char *s, int create) {
    return relative(d, s, create ? FILE_OPEN_IF : FILE_OPEN, FILE_DIRECTORY_FILE, FILE_TRAVERSE | FILE_READ_ATTRIBUTES);
}

static Dir open_base(const WCHAR *w) {
    HANDLE h = CreateFileW(w, FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    if (!plain(h)) { CloseHandle(h); return NULL; }
    return h;
}

static Dir base(const char *path) {
    WCHAR *w = wide(path);
    Dir d = w ? open_base(w) : NULL;
    free(w);
    return d;
}

static Output stage(Dir d, const char *tmp) {
    HANDLE h = relative(d, tmp, FILE_CREATE, FILE_NON_DIRECTORY_FILE,
                        GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE);
    if (!h) return NULL;
    char zone[96];
    snprintf(zone, sizeof(zone), "%s:Zone.Identifier", tmp);
    HANDLE stream = relative(d, zone, FILE_CREATE, FILE_NON_DIRECTORY_FILE,
                             GENERIC_WRITE | FILE_READ_ATTRIBUTES);
    if (stream) {
        static const char mark[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
        DWORD written;
        WriteFile(stream, mark, sizeof(mark)-1, &written, NULL);
        CloseHandle(stream);
    }
    return h;
}

static int append_output(Output h, const uint8_t *p, size_t n) {
    while (n) {
        DWORD written;
        if (!WriteFile(h, p, n > 65536 ? 65536 : (DWORD)n, &written, NULL) || !written) return 0;
        p += written;
        n -= written;
    }
    return 1;
}

static int seal(Output h) { return FlushFileBuffers(h); }

static int publish(Dir d, Output h, const char *tmp, const char *dest) {
    (void)tmp;
    WCHAR *w = wide(dest);
    if (!w) return 0;
    struct {
        BOOLEAN replace;
        HANDLE root;
        ULONG length;
        WCHAR name[272];
    } info = {0};
    info.root = d;
    info.length = (ULONG)(2 * wcslen(w));
    if (info.length > sizeof(info.name)) { free(w); return 0; }
    memcpy(info.name, w, info.length);
    free(w);
    IO_STATUS_BLOCK io;
    NTSTATUS rc = NtSetInformationFile(h, &io, &info, sizeof(info), (FILE_INFORMATION_CLASS)10);
    if (rc >= 0) return 1;
    if ((ULONG)rc != 0xc0000035UL) return 0; // STATUS_OBJECT_NAME_COLLISION
    HANDLE existing = relative(d, dest, FILE_OPEN, 0, FILE_READ_ATTRIBUTES);
    if (!existing) return 0;
    CloseHandle(existing);
    return -1;
}

// NTFS alone. Its file numbers count how often each was given, so a new file never has an old
// one's. Elsewhere a new file can have the number, and Windows gives one that takes a deleted
// file's name within 15 seconds the old one's creation time too.
static int identity(HANDLE h, uint64_t *id) {
    BY_HANDLE_FILE_INFORMATION info;
    WCHAR kind[16];
    if (!GetVolumeInformationByHandleW(h, NULL, 0, NULL, NULL, NULL, kind, 16) || wcscmp(kind, L"NTFS")) return 0;
    if (!GetFileInformationByHandle(h, &info)) return 0;
    id[0] = info.dwVolumeSerialNumber;
    id[1] = (uint64_t)info.nFileIndexHigh << 32 | info.nFileIndexLow;
    id[2] = (uint64_t)info.ftCreationTime.dwHighDateTime << 32 | info.ftCreationTime.dwLowDateTime;
    return id[2] != 0;
}

// Opening it to delete it fails while another program writes it.
static int discard(Dir d, const char *tmp, const uint64_t *made) {
    HANDLE there = relative(d, tmp, FILE_OPEN, FILE_NON_DIRECTORY_FILE, FILE_READ_ATTRIBUTES);
    if (!there) return -1;
    CloseHandle(there);
    HANDLE h = relative(d, tmp, FILE_OPEN, FILE_NON_DIRECTORY_FILE, FILE_READ_ATTRIBUTES | DELETE);
    if (!h) return -1;
    uint64_t id[3];
    if (!identity(h, id) || id[0] != made[0] || id[1] != made[1] || id[2] != made[2]) { CloseHandle(h); return -1; }
    FILE_DISPOSITION_INFO gone = {TRUE};
    int ok = SetFileInformationByHandle(h, FileDispositionInfo, &gone, sizeof(gone)) != 0;
    CloseHandle(h);
    return ok ? 1 : -1;
}

static int missing(Dir d, const char *tmp) {
    WCHAR *w = wide(tmp);
    if (!w) return 0;
    USHORT len = (USHORT)(2 * wcslen(w));
    UNICODE_STRING name = {len, len, w};
    OBJECT_ATTRIBUTES attr = {sizeof(attr), d, &name, OBJ_CASE_INSENSITIVE, NULL, NULL};
    IO_STATUS_BLOCK io;
    HANDLE h;
    NTSTATUS rc = NtCreateFile(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attr, &io, NULL, FILE_ATTRIBUTE_NORMAL,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN, FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    free(w);
    if (rc >= 0) { CloseHandle(h); return 0; }
    return (ULONG)rc == 0xc0000034UL; // STATUS_OBJECT_NAME_NOT_FOUND
}

static void finish(Dir d, Output h, const char *tmp, int saved) {
    (void)d;
    (void)tmp;
    FILE_DISPOSITION_INFO discard = {TRUE};
    if (!saved) SetFileInformationByHandle(h, FileDispositionInfo, &discard, sizeof(discard));
    CloseHandle(h);
}

#else
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/xattr.h>
#include <time.h>
#endif

typedef int Dir;
typedef struct { int fd; struct stat info; off_t size; } *Output;
#define drop close
#define DIR_FLAGS (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)

static Dir base(const char *path) { return open(path, DIR_FLAGS); }

static Dir child(Dir d, const char *s, int create) {
    if (create && mkdirat(d, s, 0700) && errno != EEXIST) return -1;
    return openat(d, s, DIR_FLAGS);
}

static int same(Dir d, Output file, const char *tmp) {
    struct stat now;
    return !fstatat(d, tmp, &now, AT_SYMLINK_NOFOLLOW) &&
           now.st_dev == file->info.st_dev && now.st_ino == file->info.st_ino;
}

static void finish(Dir d, Output file, const char *tmp, int saved) {
    (void)saved;
    if (same(d, file, tmp)) unlinkat(d, tmp, 0);
    close(file->fd);
    free(file);
}

// A number is given again once its file is gone, so when the file was made belongs to it. 0 where
// the file system doesn't say, and then nothing may be deleted by it later.
static uint64_t born(int fd) {
#ifdef __APPLE__
    struct stat it;
    if (fstat(fd, &it) || it.st_birthtimespec.tv_sec <= 0) return 0;
    return (uint64_t)it.st_birthtimespec.tv_sec * 1000000000u + (uint64_t)it.st_birthtimespec.tv_nsec;
#else
    struct statx it;
    if (statx(fd, "", AT_EMPTY_PATH, STATX_BTIME, &it) || !(it.stx_mask & STATX_BTIME) || it.stx_btime.tv_sec <= 0) return 0;
    return (uint64_t)it.stx_btime.tv_sec * 1000000000u + it.stx_btime.tv_nsec;
#endif
}

static int identity(Output file, uint64_t *id) {
    id[0] = (uint64_t)file->info.st_dev;
    id[1] = (uint64_t)file->info.st_ino;
    id[2] = born(file->fd);
    return id[2] != 0;
}

// The same plain file of this user, and nobody has locked it. Whoever writes it has.
static int discard(Dir d, const char *tmp, const uint64_t *made) {
    int fd = openat(d, tmp, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat it, now;
    int ok = !fstat(fd, &it) && S_ISREG(it.st_mode) && it.st_uid == geteuid() &&
             (uint64_t)it.st_dev == made[0] && (uint64_t)it.st_ino == made[1] && born(fd) == made[2] && !flock(fd, LOCK_EX | LOCK_NB) &&
             !fstatat(d, tmp, &now, AT_SYMLINK_NOFOLLOW) && now.st_dev == it.st_dev && now.st_ino == it.st_ino &&
             !unlinkat(d, tmp, 0);
    close(fd);
    return ok ? 1 : -1;
}

static int missing(Dir d, const char *tmp) {
    struct stat it;
    return fstatat(d, tmp, &it, AT_SYMLINK_NOFOLLOW) && errno == ENOENT;
}

static Output stage(Dir d, const char *tmp) {
    Output file = calloc(1, sizeof(*file));
    if (!file) return NULL;
    int fd = openat(d, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) { free(file); return NULL; }
    file->fd = fd;
    // Says that somebody still writes it. Windows does by how the file is opened.
    (void)flock(fd, LOCK_EX | LOCK_NB);
    if (fstat(fd, &file->info)) {
        close(fd);
        free(file);
        return NULL;
    }
#ifdef __APPLE__
    char mark[64];
    snprintf(mark, sizeof(mark), "0081;%lx;Planck;", (unsigned long)time(NULL));
    fsetxattr(fd, "com.apple.quarantine", mark, strlen(mark), 0, 0);
#endif
    return file;
}

static int append_output(Output file, const uint8_t *p, size_t n) {
    while (n) {
        ssize_t count = write(file->fd, p, n > 65536 ? 65536 : n);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return 0;
        file->size += count;
        p += count;
        n -= count;
    }
    return 1;
}

static int seal(Output file) { return fsync(file->fd) == 0; }

static int publish(Dir d, Output file, const char *tmp, const char *dest) {
    struct stat current;
    if (fstatat(d, tmp, &current, AT_SYMLINK_NOFOLLOW) ||
        current.st_dev != file->info.st_dev || current.st_ino != file->info.st_ino ||
        current.st_size != file->size) return 0;
#ifdef __linux__
    // Publish the pinned inode even if the directory entry changes.
    if (!linkat(file->fd, "", d, dest, AT_EMPTY_PATH)) return 1;
    if (errno == ENOENT || errno == EINVAL) {
        if (!same(d, file, tmp)) return 0;
        if (!linkat(d, tmp, d, dest, 0)) return 1;
    }
#else
    if (!linkat(d, tmp, d, dest, 0)) return 1;
#endif
    if (errno == EPERM || errno == ENOTSUP || errno == EXDEV || errno == EOPNOTSUPP) {
#ifdef __linux__
        if (!renameat2(d, tmp, d, dest, RENAME_NOREPLACE)) return 1;
#elif defined(__APPLE__)
        if (!renameatx_np(d, tmp, d, dest, RENAME_EXCL)) return 1;
#endif
    }
    struct stat st;
    return errno == EEXIST && !fstatat(d, dest, &st, AT_SYMLINK_NOFOLLOW) &&
           !S_ISLNK(st.st_mode) ? -1 : 0;
}
#endif

static int valid(Dir d) {
#ifdef _WIN32
    return d != NULL;
#else
    return d >= 0;
#endif
}

static int descend(Dir *d, const char *part, int create) {
    if (!*part || !strcmp(part, ".") || !strcmp(part, "..")) return 0;
    Dir next = child(*d, part, create);
    if (!valid(next)) return 0;
    drop(*d);
    *d = next;
    return 1;
}

static int publish_unique(Dir d, Output file, const char *tmp, const char *path) {
    const char *ext = strrchr(path, '.');
    if (!ext || ext == path) ext = path + strlen(path);
    for (int i = 0; i < 10000; ++i) {
        char sibling[272];
        if (i) {
            int len = snprintf(sibling, sizeof(sibling), "%.*s (%d)%s",
                               (int)(ext-path), path, i, ext);
            if (len < 0 || (size_t)len >= sizeof(sibling)) break;
        }
        int result = publish(d, file, tmp, i ? sibling : path);
        if (result < 0) continue;
        return result;
    }
    return 0;
}

static Dir destination(char *root, void *user, int create) {
#ifdef _WIN32
    if (!*root) {
        static const GUID downloads = {0x374de290,0x123f,0x4565,
            {0x91,0x64,0x39,0xc4,0x92,0x5e,0x46,0x7b}};
        PWSTR path = NULL;
        if (FAILED(SHGetKnownFolderPath(&downloads, 0, user, &path))) return NULL;
        Dir d = open_base(path);
        CoTaskMemFree(path);
        if (d && !descend(&d, "Planck", create)) { drop(d); return NULL; }
        return d;
    }
    for (char *p = root; *p; ++p) if (*p == '\\') *p = '/';
    char *start;
    if (!strncmp(root, "//", 2)) {
        char *server = strchr(root+2, '/');
        if (!server || server == root+2 || root[2] == '?' || root[2] == '.') return NULL;
        start = strchr(server+1, '/');
        if (!start) return base(root);
    } else {
        if (!root[0] || root[1] != ':' || root[2] != '/') return NULL;
        start = root+2;
    }
    char *tail = start+1;
    char first = *tail;
    *tail = 0;
    Dir d = base(root);
    *tail = first;
#else
    (void)user;
    if (!*root) {
        const char *home = getenv("HOME");
        if (!home || home[0] != '/') return -1;
        Dir d = base(home);
        if (valid(d) && (!descend(&d, "Downloads", create) || !descend(&d, "Planck", create))) {
            drop(d);
            return -1;
        }
        return d;
    }
    if (*root != '/') return -1;
    char *tail = root+1;
    Dir d = base("/");
#ifdef __APPLE__
    // System aliases used by macOS temporary directories.
    if (!strncmp(root, "/var/", 5) || !strncmp(root, "/tmp/", 5)) {
        if (valid(d)) drop(d);
        d = base(root[1] == 'v' ? "/private/var" : "/private/tmp");
        tail = root+5;
    }
#endif
#endif
    if (!valid(d)) return d;
    while (*tail) {
        char *end = strchr(tail, '/');
        if (end) *end = 0;
        if (*tail && strcmp(tail, ".") && !descend(&d, tail, create)) {
            drop(d);
#ifdef _WIN32
            return NULL;
#else
            return -1;
#endif
        }
        if (!end) break;
        tail = end+1;
    }
    return d;
}

#ifdef _WIN32
// Match the Go service: never write as LocalSystem to a user's directory.
static int user_context(HANDLE *user) {
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 0;
    union { TOKEN_USER info; BYTE buf[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]; } u;
    DWORD size;
    BOOL ok = GetTokenInformation(token, TokenUser, &u, sizeof(u), &size);
    CloseHandle(token);
    if (!ok) return 0;
    if (!IsWellKnownSid(u.info.User.Sid, WinLocalSystemSid)) return 1;
    if (!WTSQueryUserToken(WTSGetActiveConsoleSessionId(), user)) return 0;
    if (ImpersonateLoggedOnUser(*user)) return 1;
    CloseHandle(*user);
    return 0;
}
#endif

typedef struct {
    Dir dir;
    Output file;
    char tmp[64], leaf[256];
    int named; /* It has its final name, and from then on it is the user's. */
#ifdef _WIN32
    HANDLE user;
#endif
} Staging;

void *planck_file_begin(const uint8_t *dir, size_t dn, const uint8_t *name, size_t nn,
                        const uint8_t *temp, size_t tn) {
    if (!nn || !tn || tn >= 64 || (dn && memchr(dir, 0, dn)) ||
        memchr(name, 0, nn) || memchr(temp, 0, tn)) return NULL;
    char *root = calloc(dn+1, 1), *path = calloc(nn+1, 1);
    Staging *out = calloc(1, sizeof(*out));
    if (!root || !path || !out) goto done;
    if (dn) memcpy(root, dir, dn);
    memcpy(path, name, nn);
    memcpy(out->tmp, temp, tn);
    if (strpbrk(path, "\\:") || strpbrk(out->tmp, "/\\:")) goto done;
    void *user = NULL;
#ifdef _WIN32
    if (!user_context(&user)) goto done;
    out->user = user;
#endif
    out->dir = destination(root, user, 1);
    if (valid(out->dir)) {
        char *leaf = path, *slash;
        while ((slash = strchr(leaf, '/'))) {
            *slash = 0;
            if (!descend(&out->dir, leaf, 1)) break;
            leaf = slash + 1;
        }
        if (!slash && *leaf && strcmp(leaf, ".") && strcmp(leaf, "..") &&
            strlen(leaf) < sizeof(out->leaf)) {
            strcpy(out->leaf, leaf);
            out->file = stage(out->dir, out->tmp);
        }
        if (!out->file) drop(out->dir);
    }
#ifdef _WIN32
    if (user && !RevertToSelf()) abort();
    if (user && !out->file) CloseHandle(user);
#endif
done:
    free(root);
    free(path);
    if (out && out->file) return out;
    free(out);
    return NULL;
}

int32_t planck_file_append(void *ptr, const uint8_t *data, size_t n) {
    Staging *out = ptr;
    return append_output(out->file, data, n);
}

/* Before the name: the client is told that the file is saved, and a power cut must not leave an
   empty one under it. Slow, so never on a thread that anything waits for. */
int32_t planck_file_flush(void *ptr) {
    Staging *out = ptr;
    return seal(out->file);
}

/* Gives the file its final name. Nothing removes it after that. */
int32_t planck_file_publish(void *ptr) {
    Staging *out = ptr;
    if (out->named) return 1;
#ifdef _WIN32
    if (out->user && !ImpersonateLoggedOnUser(out->user)) return 0;
#endif
    out->named = publish_unique(out->dir, out->file, out->tmp, out->leaf);
#ifdef _WIN32
    if (out->user && !RevertToSelf()) abort();
#endif
    return out->named;
}

/* Without commit the part is removed. A file that has its name stays: a user may have changed it. */
int32_t planck_file_finish(void *ptr, int32_t commit) {
    Staging *out = ptr;
    int saved = out->named || (commit && planck_file_publish(ptr));
#ifdef _WIN32
    int impersonated = out->user && ImpersonateLoggedOnUser(out->user);
#endif
    finish(out->dir, out->file, out->tmp, saved);
    drop(out->dir);
#ifdef _WIN32
    if (impersonated && !RevertToSelf()) abort();
    if (out->user) CloseHandle(out->user);
#endif
    free(out);
    return saved;
}

int32_t planck_file_identity(void *ptr, uint64_t *volume, uint64_t *number, uint64_t *when) {
    Staging *out = ptr;
    uint64_t id[3];
    if (!identity(out->file, id)) return 0;
    *volume = id[0];
    *number = id[1];
    *when = id[2];
    return 1;
}

/* Removes the part of a file that `begin` with the same arguments left behind, if it is still the
   one with that identity. 1 when it did, 0 when there was none, -1 when it left one alone. Makes no folder and follows no link. */
int32_t planck_file_discard(const uint8_t *dir, size_t dn, const uint8_t *name, size_t nn,
                            const uint8_t *temp, size_t tn, uint64_t volume, uint64_t number, uint64_t when) {
    char tmp[64] = {0};
    const uint64_t made[3] = {volume, number, when};
    if (!when || !nn || !tn || tn >= sizeof(tmp) || (dn && memchr(dir, 0, dn)) || memchr(name, 0, nn) || memchr(temp, 0, tn))
        return -1;
    memcpy(tmp, temp, tn);
    char *root = calloc(dn+1, 1), *path = calloc(nn+1, 1);
    int rc = -1;
    if (!root || !path) goto done;
    if (dn) memcpy(root, dir, dn);
    memcpy(path, name, nn);
    if (strpbrk(path, "\\:") || strpbrk(tmp, "/\\:")) goto done;
    void *user = NULL;
#ifdef _WIN32
    if (!user_context(&user)) goto done;
#endif
    Dir d = destination(root, user, 0);
    if (valid(d)) {
        char *leaf = path, *slash;
        while ((slash = strchr(leaf, '/'))) {
            *slash = 0;
            if (!descend(&d, leaf, 0)) break;
            leaf = slash + 1;
        }
        if (!slash) rc = missing(d, tmp) ? 0 : discard(d, tmp, made);
        drop(d);
    }
#ifdef _WIN32
    if (user && !RevertToSelf()) abort();
    if (user) CloseHandle(user);
#endif
done:
    free(root);
    free(path);
    return rc;
}

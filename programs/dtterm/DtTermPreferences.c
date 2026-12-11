/* SPDX-License-Identifier: LGPL-2.0-or-later */

#include "DtTermPreferences.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define PREFS_NAME "dttermrc"
#define LOCK_NAME "dttermrc.lock"
#define PREFS_LIMIT 4096
#define MIN_FONT_SIZE 4
#define MAX_FONT_SIZE 72
#define DIR_FLAGS (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)
#define FILE_FLAGS (O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC)

static int
SafeDirectory(int fd, uid_t uid)
{
    struct stat st;

    return fstat(fd, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == uid &&
           !(st.st_mode & (S_IWGRP | S_IWOTH));
}

static int
OpenPreferencesDirectory(int create, uid_t *uid)
{
    const char *home;
    char *path;
    size_t len;
    int homeFd, dirFd = -1;

    /* Never consult HOME or the filesystem with elevated credentials. */
    *uid = getuid();
    if (*uid != geteuid() || getgid() != getegid())
        return -1;
    home = getenv("HOME");
    if (!home || home[0] != '/')
        return -1;

    /* Remove trailing slashes so O_NOFOLLOW applies to the home itself. */
    len = strlen(home);
    while (len > 1 && home[len - 1] == '/')
        --len;
    path = strndup(home, len);
    if (!path)
        return -1;
    homeFd = open(path, DIR_FLAGS);
    free(path);
    if (homeFd < 0)
        return -1;

    if (SafeDirectory(homeFd, *uid)) {
        dirFd = openat(homeFd, ".dt", DIR_FLAGS);
        if (dirFd < 0 && errno == ENOENT && create &&
            (mkdirat(homeFd, ".dt", 0700) == 0 || errno == EEXIST))
            dirFd = openat(homeFd, ".dt", DIR_FLAGS);
        if (dirFd >= 0 && !SafeDirectory(dirFd, *uid)) {
            close(dirFd);
            dirFd = -1;
        }
    }
    close(homeFd);
    return dirFd;
}

static int
SafeFile(const struct stat *st, uid_t uid)
{
    return S_ISREG(st->st_mode) && st->st_uid == uid && st->st_nlink == 1 &&
           !(st->st_mode & (S_IWGRP | S_IWOTH));
}

/* Returns -1 with ENOENT only if the file was absent. */
static int
OpenExistingFile(int dirFd, const char *name, int flags, uid_t uid)
{
    struct stat st;
    int fd;

    if (fstatat(dirFd, name, &st, AT_SYMLINK_NOFOLLOW) < 0)
        return -1;
    if (!SafeFile(&st, uid)) {
        errno = EACCES;
        return -1;
    }
    fd = openat(dirFd, name, flags | FILE_FLAGS);
    if (fd >= 0 && (fstat(fd, &st) < 0 || !SafeFile(&st, uid))) {
        close(fd);
        errno = EACCES;
        return -1;
    }
    return fd;
}

static int
ValidText(const char *value, size_t capacity)
{
    size_t i;

    /* Preserve fontconfig/XLFD punctuation and UTF-8, but not controls. */
    for (i = 0; i < capacity; ++i) {
        unsigned char ch = (unsigned char)value[i];

        if (ch == '\0')
            return 1;
        if (ch < ' ' || ch == 0x7f)
            return 0;
    }
    return 0;
}

static const char *
CanonicalTheme(const char *theme)
{
    static const char *const names[] = { "default", "dark", "light" };
    size_t i;

    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (strcasecmp(theme, names[i]) == 0)
            return names[i];
    return NULL;
}

static int
ParseSize(const char *value)
{
    int size = 0;

    for (; *value; ++value) {
        if (*value < '0' || *value > '9')
            return 0;
        size = 10 * size + (*value - '0');
        if (size > MAX_FONT_SIZE)
            return 0;
    }
    return size >= MIN_FONT_SIZE ? size : 0;
}

static void
ParsePreferences(char *text, size_t len, DtTermPreferences *prefs)
{
    char *end = text + len;
    char *line, *next;
    int haveFontName = 0;

    for (line = text; line < end; line = next) {
        char *stop = memchr(line, '\n', (size_t)(end - line));
        char *value;
        const char *theme;
        int size;

        if (!stop)
            stop = end;
        next = stop == end ? end : stop + 1;
        if (memchr(line, '\0', (size_t)(stop - line)))
            continue;
        if (stop > line && stop[-1] == '\r')
            --stop;
        *stop = '\0';
        value = strchr(line, '=');
        if (!value)
            continue;
        *value++ = '\0';

        if (strcmp(line, "face") == 0 && ValidText(value, sizeof(prefs->face))) {
            strcpy(prefs->face, value);
            haveFontName = 1;
        } else if (strcmp(line, "bitmap") == 0 &&
                   ValidText(value, sizeof(prefs->bitmap))) {
            strcpy(prefs->bitmap, value);
            haveFontName = 1;
        } else if (strcmp(line, "size") == 0 && (size = ParseSize(value)) != 0) {
            prefs->size = size;
        } else if (strcmp(line, "theme") == 0 &&
                   (theme = CanonicalTheme(value)) != NULL) {
            strcpy(prefs->theme, theme);
            prefs->themeSet = 1;
        }
    }
    prefs->fontSet = haveFontName && prefs->size != 0;
    if (!prefs->fontSet) {
        prefs->face[0] = prefs->bitmap[0] = '\0';
        prefs->size = 0;
    }
}

/* Treat absence as an empty file, but do not overwrite an unreadable one. */
static int
ReadPreferencesAt(int dirFd, uid_t uid, DtTermPreferences *prefs)
{
    char text[PREFS_LIMIT + 1];
    size_t len = 0;
    int fd = OpenExistingFile(dirFd, PREFS_NAME, O_RDONLY, uid);

    if (fd < 0)
        return errno == ENOENT;
    while (len < sizeof(text)) {
        ssize_t n = read(fd, text + len, sizeof(text) - len);

        if (n == 0)
            break;
        if (n > 0)
            len += (size_t)n;
        else if (errno != EINTR) {
            close(fd);
            return 0;
        }
    }
    close(fd);
    if (len > PREFS_LIMIT)
        return 0;
    ParsePreferences(text, len, prefs);
    return 1;
}

void
DtTermReadPreferences(DtTermPreferences *prefs)
{
    uid_t uid;
    int dirFd;

    if (!prefs)
        return;
    memset(prefs, 0, sizeof(*prefs));
    dirFd = OpenPreferencesDirectory(0, &uid);
    if (dirFd >= 0) {
        /* Atomic replacement means a reader needs no lock. */
        (void)ReadPreferencesAt(dirFd, uid, prefs);
        close(dirFd);
    }
}

static int
LockPreferences(int dirFd, uid_t uid)
{
    int result;
    int fd = openat(dirFd, LOCK_NAME, O_WRONLY | O_CREAT | O_EXCL | FILE_FLAGS,
                    0600);

    if (fd >= 0) {
        if (fchmod(fd, 0600) < 0) {
            close(fd);
            return -1;
        }
    } else if (errno == EEXIST) {
        fd = OpenExistingFile(dirFd, LOCK_NAME, O_WRONLY, uid);
    }
    if (fd < 0)
        return -1;
    do {
        result = flock(fd, LOCK_EX);
    } while (result < 0 && errno == EINTR);
    if (result < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int
WriteAll(int fd, const char *text, size_t len)
{
    while (len) {
        ssize_t n = write(fd, text, len);

        if (n > 0) {
            text += n;
            len -= (size_t)n;
        } else if (n == 0 || errno != EINTR) {
            return 0;
        }
    }
    return 1;
}

static int
ReplacePreferences(int dirFd, const DtTermPreferences *prefs)
{
    char text[PREFS_LIMIT + 1];
    char name[64];
    size_t len = 0;
    int fd, n, attempt, ok;

    if (prefs->fontSet) {
        n = snprintf(text, sizeof(text), "face=%s\nbitmap=%s\nsize=%d\n",
                     prefs->face, prefs->bitmap, prefs->size);
        if (n < 0 || (size_t)n >= sizeof(text))
            return 0;
        len = (size_t)n;
    }
    if (prefs->themeSet) {
        n = snprintf(text + len, sizeof(text) - len, "theme=%s\n", prefs->theme);
        if (n < 0 || (size_t)n >= sizeof(text) - len)
            return 0;
        len += (size_t)n;
    }

    /* Stay relative to the verified directory; never open a leftover temp. */
    for (attempt = 0; attempt < 100; ++attempt) {
        snprintf(name, sizeof(name), ".dttermrc.tmp.%ld.%d",
                 (long)getpid(), attempt);
        fd = openat(dirFd, name, O_WRONLY | O_CREAT | O_EXCL | FILE_FLAGS, 0600);
        if (fd >= 0)
            break;
        if (errno != EEXIST)
            return 0;
    }
    if (attempt == 100)
        return 0;

    ok = fchmod(fd, 0600) == 0 && WriteAll(fd, text, len) && fsync(fd) == 0;
    if (close(fd) < 0)
        ok = 0;
    if (ok && renameat(dirFd, name, dirFd, PREFS_NAME) == 0)
        return 1;
    unlinkat(dirFd, name, 0);
    return 0;
}

int
DtTermSavePreferences(const DtTermPreferences *prefs, int saveFont)
{
    DtTermPreferences merged = {0};
    const char *theme = NULL;
    uid_t uid;
    int dirFd, lockFd, ok = 0;

    if (!prefs)
        return 0;
    if (saveFont) {
        if (!ValidText(prefs->face, sizeof(prefs->face)) ||
            !ValidText(prefs->bitmap, sizeof(prefs->bitmap)) ||
            prefs->size < MIN_FONT_SIZE || prefs->size > MAX_FONT_SIZE)
            return 0;
    } else if (!ValidText(prefs->theme, sizeof(prefs->theme)) ||
               !(theme = CanonicalTheme(prefs->theme))) {
        return 0;
    }

    dirFd = OpenPreferencesDirectory(1, &uid);
    if (dirFd < 0)
        return 0;
    lockFd = LockPreferences(dirFd, uid);
    if (lockFd >= 0) {
        if (ReadPreferencesAt(dirFd, uid, &merged)) {
            if (saveFont) {
                strcpy(merged.face, prefs->face);
                strcpy(merged.bitmap, prefs->bitmap);
                merged.size = prefs->size;
                merged.fontSet = 1;
            } else {
                strcpy(merged.theme, theme);
                merged.themeSet = 1;
            }
            ok = ReplacePreferences(dirFd, &merged);
        }
        close(lockFd);
    }
    close(dirFd);
    return ok;
}

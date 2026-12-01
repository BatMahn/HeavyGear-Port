#include "fsutil.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return *a == *b;
}

void fs_join(char *out, size_t outlen, const char *dir, const char *name)
{
    size_t n = strlen(dir);
    int sep = n && (dir[n - 1] == '/' || dir[n - 1] == '\\');
    snprintf(out, outlen, "%s%s%s", dir, sep || !n ? "" : "/", name);
}

int fs_find_ci(const char *dir, const char *name, char *out, size_t outlen)
{
    DIR *d = opendir(dir && *dir ? dir : ".");
    if (!d) return -1;
    struct dirent *e;
    int found = -1;
    while ((e = readdir(d)) != NULL) {
        if (ieq(e->d_name, name)) {
            fs_join(out, outlen, dir, e->d_name);
            found = 0;
            break;
        }
    }
    closedir(d);
    return found;
}

uint8_t *fs_read_all(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    rewind(f);
    uint8_t *b = malloc((size_t)n + 1);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return NULL; }
    fclose(f);
    b[n] = 0;
    if (len) *len = (size_t)n;
    return b;
}

int fs_write_atomic(const char *path, const void *data, size_t len)
{
    size_t capacity = strlen(path) + 64;
    char *temp = malloc(capacity);
    if (!temp) return -1;
#ifdef _WIN32
    snprintf(temp, capacity, "%s.%lu.%lu.%lu.tmp", path, (unsigned long)GetCurrentProcessId(),
             (unsigned long)GetCurrentThreadId(), (unsigned long)GetTickCount());
    int fd = _open(temp, _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    FILE *f = fd < 0 ? NULL : _fdopen(fd, "wb");
    if (fd >= 0 && !f) _close(fd);
#else
    snprintf(temp, capacity, "%s.XXXXXX", path);
    int fd = mkstemp(temp);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "wb");
    if (fd >= 0 && !f) close(fd);
#endif
    int ok = 0;
    if (f) {
        ok = fwrite(data, 1, len, f) == len && !fflush(f);
#ifdef _WIN32
        if (ok) ok = !_commit(fd);
        if (fclose(f)) ok = 0;
        if (ok) ok = MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
        if (ok) ok = !fsync(fd);
        if (fclose(f)) ok = 0;
        if (ok) ok = !rename(temp, path);
#endif
    }
    if (!ok && fd >= 0) remove(temp);
    free(temp);
    return ok ? 0 : -1;
}

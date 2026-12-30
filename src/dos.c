/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "dos.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "platform.h"
#include "user_dirs.h"

enum {
    HANDLE_FREE = -1,
    HANDLE_DEVICE = -2,
    ERROR_FUNCTION = 1,
    ERROR_NOT_FOUND = 2,
    ERROR_NO_HANDLES = 4,
    ERROR_ACCESS = 5,
    ERROR_HANDLE = 6,
    ERROR_MEMORY = 8,
    ERROR_NO_MORE_FILES = 18,
};

bool dos_make_directories(char *path)
{
    for (char *end = path + 1; *end; ++end) {
        if (*end != '/' || end[-1] == ':') /* A drive on Windows. */
            continue;
        *end = '\0';
        int result = mkdir(path, 0700);
        *end = '/';
        if (result < 0 && errno != EEXIST)
            return false;
    }
    return mkdir(path, 0700) == 0 || errno == EEXIST;
}

char *dos_user_directory(bool config, const char *title, const char *kind)
{
    const char *base = user_dir(config ? USER_CONFIG : USER_STATE);
    char *path;
    int length = base ? asprintf(&path, "%s/%s%s", base, title, kind) : -1;
    if (length < 0)
        return NULL;
    if (!dos_make_directories(path)) {
        fprintf(stderr, "papyrus-legends: %s: %s\n", path, strerror(errno));
        free(path);
        return NULL;
    }
    return path;
}

bool dos_init(Dos *dos, const char *assets, const char *config, const char *state)
{
    *dos = (Dos){ .assets = assets, .config = config, .state = state,
                  .transfer_area = PSP_ADDRESS + REAL_TRANSFER_AREA };
    for (int i = 0; i < DOS_HANDLES; ++i)
        dos->handles[i] = i < 5 ? HANDLE_DEVICE : HANDLE_FREE;
    dos->matches = calloc(DOS_MATCHES, sizeof *dos->matches);
    return dos->matches != NULL;
}

void dos_close(Dos *dos)
{
    for (int i = 0; i < DOS_HANDLES; ++i) {
        if (dos->handles[i] >= 0)
            close(dos->handles[i]);
    }
    free(dos->matches);
}

/* Reads a DOS path and returns it relative to the root of the drive, with
   slashes and without "." components. ".." cannot leave the root. */
static bool normalize(const Dos *dos, const Machine *m, uint32_t address, char out[DOS_PATH])
{
    char path[2 * DOS_PATH];
    char name[DOS_PATH];
    size_t length = 0;
    for (; length < sizeof name; ++length) {
        if (address + length >= MEMORY_SIZE)
            return false;
        name[length] = (char)m->memory[address + length];
        if (!name[length])
            break;
        if (name[length] == '\\')
            name[length] = '/';
    }
    if (length == sizeof name)
        return false;

    const char *start = name;
    if (start[0] && start[1] == ':')
        start += 2;
    if (*start == '/')
        snprintf(path, sizeof path, "%s", start);
    else
        snprintf(path, sizeof path, "%s/%s", dos->directory, start);

    size_t used = 0;
    out[0] = '\0';
    char *save = NULL;
    for (char *part = strtok_r(path, "/", &save); part; part = strtok_r(NULL, "/", &save)) {
        if (!strcmp(part, "."))
            continue;
        if (!strcmp(part, "..")) {
            char *slash = strrchr(out, '/');
            used = slash ? (size_t)(slash - out) : 0;
            out[used] = '\0';
            continue;
        }
        /* DOS ignores the padding of fixed-size names. */
        size_t size = strlen(part);
        while (size && part[size - 1] == ' ')
            part[--size] = '\0';
        if (!size)
            continue;
        if (used + size + 2 > DOS_PATH)
            return false;
        if (used)
            out[used++] = '/';
        memcpy(out + used, part, size + 1);
        used += size;
    }
    return true;
}

/* Maps a normalized path onto the existing spelling below root. Missing
   components keep the requested name, so the result can be created. */
static bool resolve(const char *root, const char *path, char out[PATH_MAX])
{
    size_t used = (size_t)snprintf(out, PATH_MAX, "%s", root);
    bool exists = true;
    if (used >= PATH_MAX)
        return false;
    while (*path) {
        size_t length = strcspn(path, "/");
        char part[DOS_PATH];
        memcpy(part, path, length);
        part[length] = '\0';
        path += length + (path[length] == '/');
        if (exists) {
            DIR *directory = opendir(out);
            bool found = false;
            struct dirent *entry;
            while (directory && (entry = readdir(directory))) {
                if (!strcasecmp(entry->d_name, part)) {
                    memcpy(part, entry->d_name, length); /* Only the case differs. */
                    found = true;
                    break;
                }
            }
            if (directory)
                closedir(directory);
            exists = found;
        }
        int written = snprintf(out + used, PATH_MAX - used, "/%s", part);
        if (written < 0 || (size_t)written >= PATH_MAX - used)
            return false;
        used += (size_t)written;
    }
    return exists;
}

static const char *user_root(const Dos *dos, const char *path)
{
    static const char *const settings[] = { "controls.cfg", "calib.val", "gameopts.cfg", "options.cfg",
                                            "race.cfg" };
    for (size_t i = 0; i < sizeof settings / sizeof *settings; ++i)
        if (!strcasecmp(path, settings[i]))
            return dos->config;
    return dos->state;
}

static bool copy_file(const char *from, const char *to)
{
    int in = open(from, O_RDONLY | O_CLOEXEC);
    if (in < 0)
        return false;
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    bool ok = out >= 0;
    char buffer[65536];
    ssize_t count;
    while (ok && (count = read(in, buffer, sizeof buffer)) != 0)
        ok = count > 0 && write(out, buffer, (size_t)count) == count;
    close(in);
    if (out >= 0)
        close(out);
    return ok;
}

/* Without create, *shared tells whether this is the game's own copy. */
static int open_file(const Dos *dos, const char *path, bool writable, bool create, bool *shared)
{
    char user[PATH_MAX], asset[PATH_MAX];
    bool have_user = resolve(user_root(dos, path), path, user);
    bool have_asset = resolve(dos->assets, path, asset);
    *shared = !create && !writable && !have_user;
    if (*shared)
        return open(asset, O_RDONLY | O_CLOEXEC);

    if (!have_user) {
        if (!create && !have_asset) {
            errno = ENOENT;
            return -1;
        }
        char *slash = strrchr(user, '/');
        *slash = '\0';
        bool made = dos_make_directories(user);
        *slash = '/';
        if (!made || (!create && !copy_file(asset, user)))
            return -1;
    }
    return open(user, O_RDWR | O_CLOEXEC | (create ? O_CREAT | O_TRUNC : 0), 0600);
}

static int make_writable(Dos *dos, uint32_t handle)
{
    int file = dos->handles[handle];
    if (!dos->unwritten[handle])
        return file;
    bool shared;
    int copy = open_file(dos, dos->paths[handle], true, false, &shared);
    if (copy < 0)
        return -1;
    lseek(copy, lseek(file, 0, SEEK_CUR), SEEK_SET);
    close(file);
    dos->unwritten[handle] = false;
    return dos->handles[handle] = copy;
}

bool dos_state(Dos *dos, State *s)
{
    int handles[DOS_HANDLES];
    bool unwritten[DOS_HANDLES] = { 0 };
    int64_t positions[DOS_HANDLES] = { 0 };
    char paths[DOS_HANDLES][DOS_PATH];
    memcpy(handles, dos->handles, sizeof handles);
    memcpy(paths, dos->paths, sizeof paths);
    for (int i = 0; i < DOS_HANDLES; ++i)
        if (handles[i] >= 0)
            positions[i] = lseek(handles[i], 0, SEEK_CUR);
    STATE_IO(s, handles);
    STATE_IO(s, positions);
    STATE_IO(s, paths);
    if (s->loading) {
        for (int i = 0; i < DOS_HANDLES; ++i) {
            if (handles[i] < 0)
                continue;
            paths[i][DOS_PATH - 1] = '\0';
            handles[i] = open_file(dos, paths[i], false, false, &unwritten[i]);
            if (handles[i] >= 0) {
                lseek(handles[i], positions[i], SEEK_SET);
                continue;
            }
            fprintf(stderr, "papyrus-legends: %s: %s\n", paths[i], strerror(errno));
            while (i-- > 0)
                if (handles[i] >= 0)
                    close(handles[i]);
            return false;
        }
        for (int i = 0; i < DOS_HANDLES; ++i)
            if (dos->handles[i] >= 0)
                close(dos->handles[i]);
        memcpy(dos->handles, handles, sizeof handles);
        memcpy(dos->unwritten, unwritten, sizeof unwritten);
        memcpy(dos->paths, paths, sizeof paths);
    }
    STATE_IO(s, dos->directory);
    STATE_IO(s, dos->transfer_area);
    state_io(s, dos->matches, DOS_MATCHES * sizeof *dos->matches);
    STATE_IO(s, dos->match_count);
    STATE_IO(s, dos->match_next);
    return true;
}

static void dos_time(time_t when, uint16_t *date, uint16_t *clock)
{
    struct tm local;
    localtime_r(&when, &local);
    int year = local.tm_year < 80 ? 80 : local.tm_year;
    *date = (uint16_t)((year - 80) << 9 | (local.tm_mon + 1) << 5 | local.tm_mday);
    *clock = (uint16_t)(local.tm_hour << 11 | local.tm_min << 5 | local.tm_sec / 2);
}

/* Compares an 8.3 name with a DOS pattern: both parts are padded, and an
   asterisk fills the rest of its part with question marks. */
static void expand(const char *name, char out[11])
{
    memset(out, ' ', 11);
    int at = 0;
    for (; *name; ++name) {
        if (*name == '.') {
            at = 8;
        } else if (*name == '*') {
            int end = at < 8 ? 8 : 11;
            while (at < end)
                out[at++] = '?';
        } else if (at < (at < 8 ? 8 : 11)) {
            out[at++] = (char)toupper((unsigned char)*name);
        }
    }
}

static bool matches(const char *pattern, const char *name)
{
    char wanted[11], actual[11];
    expand(pattern, wanted);
    expand(name, actual);
    for (int i = 0; i < 11; ++i) {
        if (wanted[i] != '?' && wanted[i] != actual[i])
            return false;
    }
    return true;
}

static bool is_short_name(const char *name)
{
    const char *dot = strchr(name, '.');
    size_t base = dot ? (size_t)(dot - name) : strlen(name);
    return base > 0 && base <= 8 && (!dot || (strlen(dot + 1) <= 3 && !strchr(dot + 1, '.')));
}

static void find_in(Dos *dos, const char *root, const char *directory, const char *pattern,
                    unsigned attributes)
{
    char path[PATH_MAX];
    if (!resolve(root, directory, path))
        return;
    DIR *stream = opendir(path);
    if (!stream)
        return;
    struct dirent *entry;
    while ((entry = readdir(stream)) && dos->match_count < DOS_MATCHES) {
        struct stat info;
        char full[PATH_MAX];
        if (!is_short_name(entry->d_name) || !matches(pattern, entry->d_name) ||
            snprintf(full, sizeof full, "%s/%s", path, entry->d_name) >= (int)sizeof full ||
            stat(full, &info) < 0)
            continue;
        bool folder = S_ISDIR(info.st_mode);
        if (folder && !(attributes & 0x10))
            continue;
        bool known = false;
        for (int i = 0; i < dos->match_count && !known; ++i)
            known = !strcasecmp(dos->matches[i].name, entry->d_name);
        if (known)
            continue;
        DosEntry *found = &dos->matches[dos->match_count++];
        for (size_t i = 0; i <= strlen(entry->d_name); ++i)
            found->name[i] = (char)toupper((unsigned char)entry->d_name[i]);
        found->attributes = folder ? 0x10 : 0x20;
        found->size = folder ? 0 : (uint32_t)info.st_size;
        dos_time(info.st_mtime, &found->date, &found->time);
    }
    closedir(stream);
}

static int by_name(const void *a, const void *b)
{
    return strcmp(((const DosEntry *)a)->name, ((const DosEntry *)b)->name);
}

static int find_next(Dos *dos, Machine *m)
{
    if (dos->match_next >= dos->match_count)
        return ERROR_NO_MORE_FILES;
    const DosEntry *entry = &dos->matches[dos->match_next++];
    uint32_t at = dos->transfer_area;
    if (at > MEMORY_SIZE - 43)
        return ERROR_ACCESS;
    m->memory[at + 0x15] = entry->attributes;
    store16(m, at + 0x16, entry->time);
    store16(m, at + 0x18, entry->date);
    store32(m, at + 0x1a, entry->size);
    memcpy(m->memory + at + 0x1e, entry->name, sizeof entry->name);
    /* The DOS extender got it through this. */
    uint32_t real = PSP_ADDRESS + REAL_TRANSFER_AREA;
    if (at != real)
        memmove(m->memory + real, m->memory + at, 43);
    return 0;
}

static int find_first(Dos *dos, Machine *m, const char *path, unsigned attributes)
{
    char directory[DOS_PATH];
    snprintf(directory, sizeof directory, "%s", path);
    char *slash = strrchr(directory, '/');
    const char *pattern = slash ? slash + 1 : path;
    if (slash)
        *slash = '\0';
    else
        directory[0] = '\0';
    dos->match_count = dos->match_next = 0;
    find_in(dos, dos->state, directory, pattern, attributes);
    if (!*directory)
        find_in(dos, dos->config, directory, pattern, attributes);
    find_in(dos, dos->assets, directory, pattern, attributes);
    qsort(dos->matches, (size_t)dos->match_count, sizeof *dos->matches, by_name);
    return find_next(dos, m);
}

static int host_file(const Dos *dos, uint32_t handle)
{
    handle &= 0xffff;
    return handle < DOS_HANDLES ? dos->handles[handle] : HANDLE_FREE;
}

static void set_low(uint32_t *reg, uint32_t value)
{
    *reg = (*reg & 0xffff0000) | (value & 0xffff);
}

static int host_error(void)
{
    return errno == ENOENT || errno == ENOTDIR ? ERROR_NOT_FOUND : ERROR_ACCESS;
}

static bool guest_range(uint32_t address, uint32_t size)
{
    return address <= MEMORY_SIZE && size <= MEMORY_SIZE - address;
}

/* The sound settings of the later games: words for the device and port of
   the samples, bytes for IRQ and DMA, then device and port of the music.
   The host has only one card, whatever the game was set up for. */
static void adapt_sound(uint8_t *settings, uint32_t size)
{
    enum { MUSIC_OPL2 = 0xa002 };
    if (size < 10 || settings[1] != 0xe0)
        return;
    settings[2] = 0x20;
    settings[3] = 0x02;
    settings[4] = 7;
    settings[5] = 1;
    if (settings[7] == MUSIC_OPL2 >> 8) {
        settings[6] = MUSIC_OPL2 & 0xff;
        settings[8] = 0x88;
        settings[9] = 0x03;
    }
}

void dos_interrupt(Dos *dos, Machine *m, Registers *r)
{
    unsigned function = r->eax >> 8 & 0xff;
    uint32_t ds_edx = selector_base(m, r->ds) + r->edx;
    char path[DOS_PATH];
    int error = 0;

    switch (function) {
    case 0x02:
        putchar((int)(r->edx & 0xff));
        break;
    case 0x09:
        for (uint32_t at = ds_edx; at < MEMORY_SIZE && m->memory[at] != '$'; ++at)
            putchar(m->memory[at]);
        fflush(stdout);
        break;
    case 0x0b:
        r->eax &= ~0xffu;
        break;
    case 0x0d:
        break;
    case 0x0e:
        r->eax = (r->eax & ~0xffu) | 5;
        break;
    case 0x19:
        r->eax = (r->eax & ~0xffu) | 2; /* C: */
        break;
    case 0x1a:
        dos->transfer_area = ds_edx;
        break;
    case 0x25:
        m->vectors[r->eax & 0xff] = (Vector){ r->ds, r->edx };
        break;
    case 0x2a: {
        time_t now = time(NULL);
        struct tm local;
        localtime_r(&now, &local);
        r->eax = (r->eax & ~0xffu) | (uint32_t)local.tm_wday;
        set_low(&r->ecx, (uint32_t)local.tm_year + 1900);
        set_low(&r->edx, (uint32_t)(local.tm_mon + 1) << 8 | (uint32_t)local.tm_mday);
        break;
    }
    case 0x2c: {
        struct timeval now;
        struct tm local;
        gettimeofday(&now, NULL);
        time_t seconds = now.tv_sec;
        localtime_r(&seconds, &local);
        set_low(&r->ecx, (uint32_t)local.tm_hour << 8 | (uint32_t)local.tm_min);
        set_low(&r->edx, (uint32_t)local.tm_sec << 8 | (uint32_t)(now.tv_usec / 10000));
        break;
    }
    case 0x2f:
        r->es = SELECTOR_DATA;
        r->ebx = dos->transfer_area;
        break;
    case 0x30:
        r->eax = 0x0005; /* MS-DOS 5.0 and no Phar Lap or Ergo signature. */
        r->ebx = r->ecx = 0;
        break;
    case 0x33:
        r->edx &= ~0xffu;
        break;
    case 0x35: {
        const Vector *vector = &m->vectors[r->eax & 0xff];
        r->es = vector->selector;
        r->ebx = vector->offset;
        break;
    }
    case 0x36:
        set_low(&r->eax, 32);
        set_low(&r->ebx, 0x7fff);
        set_low(&r->ecx, 512);
        set_low(&r->edx, 0xffff);
        break;
    case 0x3b:
        if (!normalize(dos, m, ds_edx, path)) {
            error = 3;
        } else {
            char host[PATH_MAX];
            if (resolve(dos->assets, path, host) || resolve(dos->state, path, host))
                snprintf(dos->directory, sizeof dos->directory, "%s", path);
            else
                error = 3;
        }
        break;
    case 0x39: { /* Create directory. */
        char host[PATH_MAX];
        if (!normalize(dos, m, ds_edx, path) || resolve(dos->state, path, host) ||
            !dos_make_directories(host))
            error = ERROR_ACCESS;
        break;
    }
    case 0x3c:
    case 0x3d: {
        int handle = 5;
        while (handle < DOS_HANDLES && dos->handles[handle] != HANDLE_FREE)
            ++handle;
        if (handle == DOS_HANDLES) {
            error = ERROR_NO_HANDLES;
            break;
        }
        if (!normalize(dos, m, ds_edx, path)) {
            error = ERROR_NOT_FOUND;
            break;
        }
        const char *leaf = strrchr(path, '/');
        leaf = leaf ? leaf + 1 : path;
        if (!strcasecmp(leaf, "con") || !strcasecmp(leaf, "nul") || !strcasecmp(leaf, "prn")) {
            dos->handles[handle] = HANDLE_DEVICE;
        } else {
            bool shared;
            int file = open_file(dos, path, false, function == 0x3c, &shared);
            struct stat info;
            if (file >= 0 && fstat(file, &info) == 0 && !S_ISREG(info.st_mode)) {
                close(file);
                file = -1;
                errno = EACCES;
            }
            if (file < 0) {
                error = host_error();
                if (m->trace)
                    fprintf(stderr, "dos: open %s: %s\n", path, strerror(errno));
                break;
            }
            dos->handles[handle] = file;
            dos->unwritten[handle] = shared;
            snprintf(dos->paths[handle], sizeof dos->paths[handle], "%s", path);
            if (m->trace)
                fprintf(stderr, "dos: %s %s = %d\n", function == 0x3c ? "create" : "open", path, handle);
        }
        r->eax = (uint32_t)handle;
        break;
    }
    case 0x3e: {
        int file = host_file(dos, r->ebx);
        if (file == HANDLE_FREE) {
            error = ERROR_HANDLE;
            break;
        }
        if (file >= 0)
            close(file);
        if ((r->ebx & 0xffff) >= 5) {
            dos->handles[r->ebx & 0xffff] = HANDLE_FREE;
            dos->unwritten[r->ebx & 0xffff] = false;
        }
        break;
    }
    case 0x3f:
    case 0x40: {
        int file = host_file(dos, r->ebx);
        uint32_t size = r->ecx;
        if (file == HANDLE_FREE) {
            error = ERROR_HANDLE;
        } else if (!guest_range(ds_edx, size)) {
            error = ERROR_ACCESS;
        } else if (file == HANDLE_DEVICE) {
            if (function == 0x40)
                fwrite(m->memory + ds_edx, 1, size, stdout);
            fflush(stdout);
            r->eax = function == 0x40 ? size : 0;
        } else if (function == 0x40 && (file = make_writable(dos, r->ebx & 0xffff)) < 0) {
            error = ERROR_ACCESS;
        } else if (function == 0x40 && !size) {
            off_t at = lseek(file, 0, SEEK_CUR);
            if (at < 0 || ftruncate(file, at) < 0)
                error = ERROR_ACCESS;
            r->eax = 0;
        } else {
            uint32_t done = 0;
            while (done < size) {
                ssize_t count = function == 0x3f ? read(file, m->memory + ds_edx + done, size - done)
                                                 : write(file, m->memory + ds_edx + done, size - done);
                if (count < 0 && errno == EINTR)
                    continue;
                if (count < 0)
                    error = ERROR_ACCESS;
                if (count <= 0)
                    break;
                done += (uint32_t)count;
            }
            dos->reads += function == 0x3f;
            if (function == 0x3f)
                uc_ctl_remove_cache(m->uc, ds_edx, (uint64_t)ds_edx + done);
            const char *name = strrchr(dos->paths[r->ebx & 0xffff], '/');
            name = name ? name + 1 : dos->paths[r->ebx & 0xffff];
            if (function == 0x3f && !strcasecmp(name, "sound.cfg") &&
                lseek(file, 0, SEEK_CUR) == (off_t)done)
                adapt_sound(m->memory + ds_edx, done);
            if (!error)
                r->eax = done;
        }
        break;
    }
    case 0x41: {
        char host[PATH_MAX];
        if (!normalize(dos, m, ds_edx, path))
            error = ERROR_NOT_FOUND;
        else if (resolve(user_root(dos, path), path, host))
            error = unlink(host) < 0 ? host_error() : 0;
        else /* The game's own files stay. */
            error = resolve(dos->assets, path, host) ? ERROR_ACCESS : ERROR_NOT_FOUND;
        break;
    }
    case 0x42: {
        int file = host_file(dos, r->ebx);
        int whence = (int)(r->eax & 0xff);
        off_t offset = (int32_t)((r->ecx & 0xffff) << 16 | (r->edx & 0xffff));
        if (file < 0 || whence > 2) {
            error = ERROR_HANDLE;
            break;
        }
        off_t at = lseek(file, offset, whence == 0 ? SEEK_SET : whence == 1 ? SEEK_CUR : SEEK_END);
        if (at < 0) {
            error = 25;
            break;
        }
        set_low(&r->eax, (uint32_t)at);
        set_low(&r->edx, (uint32_t)at >> 16);
        break;
    }
    case 0x43: {
        char host[PATH_MAX];
        if (!normalize(dos, m, ds_edx, path) ||
            (!resolve(user_root(dos, path), path, host) && !resolve(dos->assets, path, host)))
            error = ERROR_NOT_FOUND;
        else
            set_low(&r->ecx, 0x20);
        break;
    }
    case 0x44: {
        int file = host_file(dos, r->ebx);
        if ((r->eax & 0xff) > 1)
            error = ERROR_FUNCTION;
        else if (file == HANDLE_FREE)
            error = ERROR_HANDLE;
        else
            r->edx = file == HANDLE_DEVICE ? 0x80d3 : 0x0002;
        break;
    }
    case 0x47: {
        uint32_t at = selector_base(m, r->ds) + r->esi;
        if (guest_range(at, 64)) {
            snprintf((char *)m->memory + at, 64, "%.63s", dos->directory);
            for (char *c = (char *)m->memory + at; *c; ++c)
                *c = *c == '/' ? '\\' : (char)toupper((unsigned char)*c);
        }
        break;
    }
    case 0x48: {
        uint32_t size = (r->ebx & 0xffff) << 4;
        uint32_t address = memory_allocate(m, DOS_HEAP_START, DOS_HEAP_END, size);
        if (address) {
            r->eax = selector_allocate(m, address, size - 1);
        } else {
            r->ebx = memory_largest(m, DOS_HEAP_START, DOS_HEAP_END) >> 4;
            error = ERROR_MEMORY;
        }
        break;
    }
    case 0x49:
        if (!memory_release(m, selector_base(m, r->es)))
            error = 9;
        break;
    case 0x4a:
        /* The program resizes its own block, which is already in place. */
        break;
    case 0x4c:
        m->exited = true;
        m->exit_code = (int)(r->eax & 0xff);
        break;
    case 0x4e:
        error = normalize(dos, m, ds_edx, path) ? find_first(dos, m, path, r->ecx & 0xff)
                                                : ERROR_NOT_FOUND;
        break;
    case 0x4f:
        error = find_next(dos, m);
        break;
    case 0x56: {
        char target[DOS_PATH], from[PATH_MAX], to[PATH_MAX];
        if (!normalize(dos, m, ds_edx, path) ||
            !normalize(dos, m, selector_base(m, r->es) + r->edi, target) ||
            !resolve(user_root(dos, path), path, from))
            error = ERROR_NOT_FOUND;
        else if (resolve(user_root(dos, target), target, to) || rename(from, to) < 0)
            error = ERROR_ACCESS;
        break;
    }
    case 0x57: {
        struct stat info;
        int file = host_file(dos, r->ebx);
        if (file < 0 || fstat(file, &info) < 0) {
            error = ERROR_HANDLE;
        } else if (!(r->eax & 0xff)) {
            uint16_t date, clock;
            dos_time(info.st_mtime, &date, &clock);
            set_low(&r->ecx, clock);
            set_low(&r->edx, date);
        }
        break;
    }
    case 0xff:
        if ((r->edx & 0xffff) == 0x78) /* DOS/4G installation check. */
            r->eax = 0x4734ffff;
        break;
    default:
        fprintf(stderr, "papyrus-legends: unsupported DOS function %02x (eax=%08x)\n", function, r->eax);
        error = ERROR_FUNCTION;
    }

    if (error) {
        set_low(&r->eax, (uint32_t)error);
        r->flags |= CARRY;
    } else {
        r->flags &= ~(uint32_t)CARRY;
    }
}

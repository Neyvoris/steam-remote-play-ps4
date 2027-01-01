/* SPDX-License-Identifier: GPL-3.0-only */
#include "startup.h"
#include <fcntl.h>
#include <orbis/libkernel.h>
#include <stdint.h>

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

// Never hold the queue lock across filesystem operations. A stalled drive
// may drop diagnostics, but cannot make the presentation loop wait for I/O.
enum { LOG_CAPACITY = 128 };
typedef struct { size_t size; char data[288]; } Entry;
static Entry queue[LOG_CAPACITY];
static unsigned head, count;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t available;
static pthread_t writer;
static bool stopping;
static int log_fd = -1;
static uint64_t opened_at;

/* A forgotten stream must not fill the console's drive. */
static const size_t log_limit = 8 * 1024 * 1024;
static size_t log_written;

static void *write_log(void *unused)
{
    (void)unused;
    for (;;) {
        pthread_mutex_lock(&lock);
        while (!count && !stopping) pthread_cond_wait(&available, &lock);
        if (!count) {
            pthread_mutex_unlock(&lock);
            break;
        }
        Entry e = queue[head];
        head = (head + 1) % LOG_CAPACITY;
        --count;
        pthread_mutex_unlock(&lock);
        if (log_written + e.size > log_limit) continue;
        log_written += e.size;
        for (size_t pos = 0; pos < e.size;) {
            int n = sceKernelWrite(log_fd, e.data + pos, e.size - pos);
            if (n <= 0) break;
            pos += (size_t)n;
        }
    }
    return NULL;
}

/* Session logs live outside the pairing folder, so the whole folder can be
 * shared or opened over FTP without exposing the device secret. */
#define LOG_DIRECTORY "/data/steam-remote-ps4-logs"
enum { KEPT_LOGS = 30, LOG_NAME = 40, MAX_LISTED_LOGS = 128 };
static char log_path[96];

const char *startup_log_path(void)
{
    return log_path;
}

static bool is_log_name(const char *name)
{
    const size_t length = strlen(name);
    return length > 8 && length < LOG_NAME && memcmp(name, "log-", 4) == 0 &&
           strcmp(name + length - 4, ".txt") == 0;
}

/* A console without a set clock reports 1970, so files are numbered in order.
 * 0.2.13 names start with an eight-digit date instead and count as older. */
static unsigned log_number(const char *name)
{
    unsigned number = 0, digits = 0;
    for (const char *at = name + 4; *at >= '0' && *at <= '9'; ++at, ++digits) number = number * 10 + (unsigned)(*at - '0');
    return digits && digits < 8 ? number : 0;
}

static bool older_log(const char *a, const char *b)
{
    const unsigned first = log_number(a), second = log_number(b);
    return first != second ? first < second : strcmp(a, b) < 0;
}

/* Returns the number for the next log. */
static unsigned remove_old_logs(void)
{
    unsigned newest = 0;
    static char names[MAX_LISTED_LOGS][LOG_NAME];
    unsigned found = 0;
    const int directory = sceKernelOpen(LOG_DIRECTORY, O_RDONLY | 0x00020000 /* O_DIRECTORY */, 0);
    if (directory < 0) return 1;
    _Alignas(8) static char block[65536];
    int size;
    while ((size = sceKernelGetdents(directory, block, sizeof(block))) > 0) {
        /* FreeBSD 9 dirent: u32 file number, u16 record length, u8 type, u8 name length, name. */
        for (int at = 0; at + 8 < size;) {
            uint16_t record;
            memcpy(&record, block + at + 4, sizeof(record));
            if (record < 9 || record > size - at) break;
            const char *name = block + at + 8;
            if (memchr(name, 0, record - 8) && is_log_name(name) && found < MAX_LISTED_LOGS) {
                if (log_number(name) > newest) newest = log_number(name);
                strcpy(names[found++], name);
            }
            at += record;
        }
    }
    sceKernelClose(directory);
    while (found >= KEPT_LOGS) {
        unsigned oldest = 0;
        for (unsigned i = 1; i < found; ++i)
            if (older_log(names[i], names[oldest])) oldest = i;
        char path[96];
        snprintf(path, sizeof(path), LOG_DIRECTORY "/%s", names[oldest]);
        sceKernelUnlink(path);
        memmove(names[oldest], names[--found], LOG_NAME);
    }
    return newest + 1;
}

static int create_log(void)
{
    sceKernelMkdir(LOG_DIRECTORY, 0777);
    sceKernelChmod(LOG_DIRECTORY, 0777); /* mkdir is subject to umask */
    const unsigned number = remove_old_logs();
    char stamp[24] = "";
    const time_t now = time(NULL);
    struct tm *local = now == (time_t)-1 ? NULL : localtime(&now);
    if (local && local->tm_year >= 120) strftime(stamp, sizeof(stamp), "-%Y%m%d-%H%M%S", local);
    for (unsigned copy = 0; copy < 10; ++copy) {
        snprintf(log_path, sizeof(log_path), LOG_DIRECTORY "/log-%05u%s.txt", (number + copy) % 10000000, stamp);
        const int fd = sceKernelOpen(log_path, O_WRONLY | O_CREAT | O_EXCL, 0666);
        if (fd >= 0) {
            sceKernelChmod(log_path, 0666);
            return fd;
        }
    }
    log_path[0] = 0;
    return -1;
}

void startup_log_open(void)
{
    opened_at = sceKernelGetProcessTime();
    log_fd = create_log();
    if (log_fd < 0) return;
    stopping = false;
    bool ready = pthread_cond_init(&available, NULL) == 0;
    if (!ready || pthread_create(&writer, NULL, write_log, NULL) != 0) {
        if (ready) pthread_cond_destroy(&available);
        sceKernelClose(log_fd);
        log_fd = -1;
        return;
    }
    startup_log_step("Steam Remote Play PS4 0.2.15: main entered");
}

bool startup_log_available(void)
{
    return log_fd >= 0;
}

static void write_step(const char *name, const char *suffix, size_t suffix_len)
{
    if (log_fd < 0) return;
    char line[288];
    const uint64_t elapsed = (sceKernelGetProcessTime() - opened_at) / 1000;
    size_t length = (size_t)snprintf(line, 24, "[%6u.%03u] ", (unsigned)(elapsed / 1000), (unsigned)(elapsed % 1000));
    const size_t prefix = length;
    while (length < sizeof(line) - suffix_len && name[length - prefix]) {
        line[length] = name[length - prefix];
        ++length;
    }
    for (size_t i = 0; i < suffix_len; ++i) line[length + i] = suffix[i];
    pthread_mutex_lock(&lock);
    if (!stopping && count < LOG_CAPACITY) {
        Entry *e = &queue[(head + count) % LOG_CAPACITY];
        e->size = length + suffix_len;
        memcpy(e->data, line, e->size);
        ++count;
        pthread_cond_signal(&available);
    }
    pthread_mutex_unlock(&lock);
}

void startup_log_step(const char *name)
{
    char newline[] = "\n";
    write_step(name, newline, 1);
}

void startup_log_result(const char *name, int result)
{
    char line[] = " = 0x00000000\n";
    const char digits[] = "0123456789abcdef";
    uint32_t code = (uint32_t)result;
    for (unsigned i = 0; i < 8; ++i) line[5 + i] = digits[(code >> (28 - 4 * i)) & 0xf];
    write_step(name, line, sizeof(line) - 1);
}

void startup_log_close(void)
{
    if (log_fd < 0) return;
    pthread_mutex_lock(&lock);
    stopping = true;
    pthread_cond_signal(&available);
    pthread_mutex_unlock(&lock);
    pthread_join(writer, NULL);
    pthread_cond_destroy(&available);
    sceKernelFsync(log_fd);
    sceKernelClose(log_fd);
    log_fd = -1;
}

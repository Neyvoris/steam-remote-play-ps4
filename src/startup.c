/* SPDX-License-Identifier: GPL-3.0-only */
#include "startup.h"
#include <fcntl.h>
#include <orbis/libkernel.h>
#include <stdint.h>

#include <pthread.h>
#include <string.h>

// Never hold the queue lock across filesystem operations. A stalled drive
// may drop diagnostics, but cannot make the presentation loop wait for I/O.
enum { LOG_CAPACITY = 128 };
typedef struct { size_t size; char data[256]; } Entry;
static Entry queue[LOG_CAPACITY];
static unsigned head, count;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t available;
static pthread_t writer;
static bool stopping;
static int log_fd = -1;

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
        for (size_t pos = 0; pos < e.size;) {
            int n = sceKernelWrite(log_fd, e.data + pos, e.size - pos);
            if (n <= 0) break;
            pos += (size_t)n;
        }
    }
    return NULL;
}

void startup_log_open(void)
{
    sceKernelMkdir("/data/steam-remote-ps4", 0700);
    log_fd = sceKernelOpen("/data/steam-remote-ps4/startup.log", O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (log_fd < 0) return;
    stopping = false;
    bool ready = pthread_cond_init(&available, NULL) == 0;
    if (!ready || pthread_create(&writer, NULL, write_log, NULL) != 0) {
        if (ready) pthread_cond_destroy(&available);
        sceKernelClose(log_fd);
        log_fd = -1;
        return;
    }
    startup_log_step("Steam Remote Play PS4 0.2.11: main entered");
}

bool startup_log_available(void)
{
    return log_fd >= 0;
}

static void write_step(const char *name, const char *suffix, size_t suffix_len)
{
    if (log_fd < 0) return;
    char line[256];
    size_t length = 0;
    while (length < sizeof(line) - suffix_len && name[length]) {
        line[length] = name[length];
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

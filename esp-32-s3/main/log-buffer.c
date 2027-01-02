// (c) 2027, Christian Schüler, hello@christianschueler.at

// keeps a copy of the latest printf output in RAM, e.g. to show it in the settings portal
// - replaces stdout by a stream which writes to the console as before and additionally into a ring buffer
// - relies on stdout being shared by all tasks (picolibc, default since ESP-IDF 6)

#include <stdio.h>
#include <stdio-bufio.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "log-buffer.h"

static char log_buffer[LOG_BUFFER_SIZE];
static size_t log_position = 0;         // where to write next
static bool log_wrapped = false;        // true when old output has been overwritten
static portMUX_TYPE log_lock = portMUX_INITIALIZER_UNLOCKED;
static char log_line_buffer[128];       // used by the stream to collect a line

static ssize_t log_write(void *cookie, const void *data, size_t length) {
    size_t count = length;
    const char *source = data;
    if (count > LOG_BUFFER_SIZE) {      // only the end fits
        source += count - LOG_BUFFER_SIZE;
        count = LOG_BUFFER_SIZE;
    }

    portENTER_CRITICAL(&log_lock);
    size_t first = LOG_BUFFER_SIZE - log_position;      // space until the end of the buffer
    if (first > count) first = count;
    memcpy(log_buffer + log_position, source, first);
    memcpy(log_buffer, source + first, count - first);
    if (log_position + count >= LOG_BUFFER_SIZE) log_wrapped = true;
    log_position = (log_position + count) % LOG_BUFFER_SIZE;
    portEXIT_CRITICAL(&log_lock);

    write(STDOUT_FILENO, data, length);     // console, as before
    return length;
}

size_t log_buffer_read(char *out) {
    portENTER_CRITICAL(&log_lock);
    size_t old = log_wrapped ? LOG_BUFFER_SIZE - log_position : 0;
    memcpy(out, log_buffer + log_position, old);
    memcpy(out + old, log_buffer, log_position);
    size_t length = old + log_position;
    bool wrapped = log_wrapped;
    portEXIT_CRITICAL(&log_lock);
    out[length] = 0;

    // the oldest line is most probably incomplete -> skip it
    char *line_end = wrapped ? strchr(out, '\n') : NULL;
    if (line_end != NULL) {
        length -= line_end + 1 - out;
        memmove(out, line_end + 1, length + 1);
    }
    return length;
}

// line buffered like the original stdout, see picolibc_init.c in ESP-IDF.
// do not use fopencookie() + setvbuf() instead: setvbuf() has no effect there, but reports success
static struct __file_bufio log_stream = FDEV_SETUP_BUFIO_PTR(NULL, log_line_buffer, sizeof(log_line_buffer), NULL, log_write, NULL, NULL, __SWR, __BLBF);

void log_buffer_init() {
    fflush(stdout);
    stdout = &log_stream.xfile.cfile.file;
    printf("log buffer: initialized.\n");
}

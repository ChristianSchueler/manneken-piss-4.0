// (c) 2027, Christian Schüler, hello@christianschueler.at

// keeps a copy of the latest printf output in RAM, e.g. to show it in the settings portal
// - replaces stdout by a stream which writes to the console as before and additionally into a ring buffer
// - relies on stdout being shared by all tasks (picolibc, default since ESP-IDF 6)
// - on any error the normal output stays active

#include <stdio.h>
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

static ssize_t log_write(void *cookie, const char *data, size_t length) {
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

void log_buffer_init() {
    cookie_io_functions_t functions = { .write = log_write };
    FILE *stream = fopencookie(NULL, "w", functions);
    if (stream == NULL || setvbuf(stream, log_line_buffer, _IOLBF, sizeof(log_line_buffer)) != 0) {
        printf("log buffer: ERROR initializing, continuing without\n");
        return;
    }

    fflush(stdout);
    stdout = stream;
    printf("log buffer: initialized.\n");
}

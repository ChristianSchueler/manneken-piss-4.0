// (c) 2027, Christian Schüler, hello@christianschueler.at

#ifndef LOG_BUFFER_H
#define LOG_BUFFER_H

#include <stddef.h>

#define LOG_BUFFER_SIZE 8192        // how many bytes of the latest output to keep

void log_buffer_init();

// copies the buffered output as string, oldest first. returns its length; out needs LOG_BUFFER_SIZE + 1 bytes
size_t log_buffer_read(char *out);

#endif

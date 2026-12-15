#ifndef SC_AUTOMATION_FILE_H
#define SC_AUTOMATION_FILE_H

#include "common.h"

#include <stdbool.h>
#include <stddef.h>

/**
 * Write data to dir/filename, replacing any existing file
 *
 * The data is first written to a temporary file, which is then renamed, so
 * that the target file is never partially written.
 */
bool
sc_automation_write_file(const char *dir, const char *filename,
                         const char *data, size_t len);

/**
 * Indicate if dir/filename exists
 */
bool
sc_automation_file_exists(const char *dir, const char *filename);

#endif

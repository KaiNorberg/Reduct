#ifndef REDUCT_NUMBER_H
#define REDUCT_NUMBER_H 1

#include <reduct/defs.h>

#include <stdbool.h>
#include <stddef.h>

/**
 * @file number.h
 * @brief Functions to convert to and from numbers.
 * @defgroup number Numbers
 *
 * @{
 */

#define REDUCT_NUMBER_MAX_LENGTH 70 ///< The maximum length of a string that can be read as a number.

/**
 * @brief Parse the number that a range of text represents.

 * @param str The text to parse.
 * @param len The length of the text.
 * @param value Where to store the value, untouched unless the text held a number.
 * @return True if the text held a number, false otherwise.
 */
REDUCT_API REDUCT_WARN_UNUSED_RESULT bool reduct_number_parse(const char* str, size_t len, double* value);

/**
 * @brief Format a number as text.
 *
 * @param buffer The buffer to write into, always null terminated.
 * @param size The capacity of the buffer.
 * @param value The number to format.
 * @return The number of characters that would have been written, as `snprintf` returns.
 */
REDUCT_API int reduct_number_format(char* buffer, size_t size, double value);

/** @} */

#endif

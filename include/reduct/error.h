#ifndef REDUCT_ERROR_H
#define REDUCT_ERROR_H 1

#include <reduct/defs.h>
#include <reduct/site.h>

struct reduct;
struct reduct_item;

#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

/**
 * @file error.h
 * @brief Error handling and reporting.
 * @defgroup error Error
 *
 * @{
 */

#define REDUCT_ERROR_MAX_LEN 128     ///< Maximum length of an error string.
#define REDUCT_ERROR_BACKTRACE_MAX 8 ///< Maximum number of backtrace frames.

/**
 * @brief Error type enumeration.
 * @enum reduct_error_type_t
 */
typedef enum reduct_error_type
{
    REDUCT_ERROR_TYPE_NONE,
    REDUCT_ERROR_TYPE_SYNTAX,
    REDUCT_ERROR_TYPE_COMPILE,
    REDUCT_ERROR_TYPE_RUNTIME,
    REDUCT_ERROR_TYPE_INTERNAL,
} reduct_error_type_t;

/**
 * @brief Error structure.
 * @struct reduct_error_t
 */
typedef struct reduct_error
{
    reduct_site_t site;      ///< The site the error is reported at.
    jmp_buf jmp;             ///< Jump buffer of the handler.
    reduct_error_type_t type; ///< The type of the error.
    char message[REDUCT_ERROR_MAX_LEN];                      ///< The formatted error message.
    struct reduct_error* prev;                               ///< Previous error handler in the stack.
    struct reduct* reduct;                                   ///< The owning Reduct structure.
    size_t evalFrameCount;                                   ///< The frame count when the handler was pushed.
    size_t evalRegCount;                                     ///< The register count when the handler was pushed.
    size_t scratchSize;                                      ///< The scratch depth when the handler was pushed.
    reduct_site_t frames[REDUCT_ERROR_BACKTRACE_MAX];        ///< The sites of the frames below the error.
    uint8_t frameCount;                                      ///< The number of backtrace frames.
} reduct_error_t;

/**
 * @brief Create a Reduct error structure.
 *
 * @return A new Reduct error structure initialized to zero.
 */
#define REDUCT_ERROR() ((reduct_error_t){0})

/**
 * @brief Check if an error structure indicates a successful operation.
 *
 * @param _error Pointer to the error structure.
 */
#define REDUCT_ERROR_SUCCESS(_error) ((_error)->type == REDUCT_ERROR_TYPE_NONE)

/**
 * @brief Push a new error handler onto the stack.
 *
 * This will cause the provided error handler to be called when an error occurs instead of the previous one.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param error Pointer to the error structure to push.
 */
REDUCT_API void reduct_error_push(struct reduct* reduct, reduct_error_t* error);

/**
 * @brief Pop the current error handler from the stack.
 *
 * If the handler caught an error, the evaluator is unwound to the state it was in when the handler was pushed.
 *
 * @param reduct Pointer to the Reduct structure.
 */
REDUCT_API void reduct_error_pop(struct reduct* reduct);

/**
 * @brief Raise an error into the current handler.
 *
 * If the site does not point anywhere, because the caller does not know where the error belongs, the site of the
 * instruction being executed is used instead. This is the only function that raises an error, the macros below only
 * decide the site and the type.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param site The site to report the error at, or `REDUCT_SITE_NONE` for the instruction being executed.
 * @param type The type of the error.
 * @param message The error message format string.
 * @param ... The arguments for the format string.
 */
REDUCT_API REDUCT_NORETURN void reduct_error_raise(struct reduct* reduct, reduct_site_t site,
    reduct_error_type_t type, const char* message, ...);

/**
 * @brief Format and print the error to a file.
 *
 * Prints the location, the message and a snippet of the offending source text, followed by the stack trace for runtime
 * errors.
 *
 * @param error Pointer to the error structure.
 * @param file The file to print to.
 */
REDUCT_API void reduct_error_print(const reduct_error_t* error, FILE* file);

/**
 * @brief Execute a block of code safely, catching any Reduct errors.
 *
 * @warning Do not use `return`, `break`, `continue`, or `goto` to exit the block, as it
 * will skip the necessary error stack cleanup. Use a status variable instead.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _error Pointer to the error structure.
 */
#define REDUCT_ERROR_TRY(_reduct, _error)                                                                              \
    for (int _once = (reduct_error_push((_reduct), (_error)), 0); _once < 1; (reduct_error_pop(_reduct), _once++))    \
        if (setjmp((_error)->jmp) == 0)

/**
 * @brief Throw a runtime error at the instruction being executed.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param ... The error message format string and any optional arguments.
 */
#define REDUCT_ERROR_THROW(_reduct, ...)                                                                               \
    reduct_error_raise((_reduct), REDUCT_SITE_NONE, REDUCT_ERROR_TYPE_RUNTIME, __VA_ARGS__)

/**
 * @brief Throw a runtime error at the site of a value.
 *
 * Used by natives reporting an error about one of the values they were given, which is where the error belongs rather
 * than the native that noticed it. A value that is not an item, such as a number, has no site, and the error is then
 * reported at the instruction being executed.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _handle The handle of the value the error is about.
 * @param ... The error message format string and any optional arguments.
 */
#define REDUCT_ERROR_THROW_AT(_reduct, _handle, ...)                                                                   \
    reduct_error_raise((_reduct), reduct_handle_get_site(_handle), REDUCT_ERROR_TYPE_RUNTIME, __VA_ARGS__)

/**
 * @brief Throw an internal error at the instruction being executed.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param ... The error message format string and any optional arguments.
 */
#define REDUCT_ERROR_INTERNAL(_reduct, ...)                                                                            \
    reduct_error_raise((_reduct), REDUCT_SITE_NONE, REDUCT_ERROR_TYPE_INTERNAL, __VA_ARGS__)

/**
 * @brief Throw a runtime error if the expression is false.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _expr The expression to check.
 * @param ... The error message format string and any optional arguments.
 */
#define REDUCT_ERROR_ASSERT(_reduct, _expr, ...)                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (REDUCT_UNLIKELY(!(_expr)))                                                                                 \
        {                                                                                                              \
            REDUCT_ERROR_THROW(_reduct, __VA_ARGS__);                                                                 \
        }                                                                                                              \
    } while (0)

/**
 * @brief Rethrow an existing error.
 *
 * The error keeps the site it was originally raised at, so it survives a rethrow.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _error Pointer to the error structure.
 */
#define REDUCT_ERROR_RETHROW(_reduct, _error)                                                                          \
    reduct_error_raise((_reduct), (_error)->site, REDUCT_ERROR_TYPE_RUNTIME, "%s", (_error)->message)

/** @} */

#endif

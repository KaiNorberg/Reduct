#ifndef REDUCT_STRING_H
#define REDUCT_STRING_H 1

#include <reduct/arena.h>
#include <reduct/defs.h>
#include <reduct/native.h>
#include <reduct/schema.h>
#include <reduct/sync.h>

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

struct reduct;

/**
 * @file string.h
 * @brief String representation and operations.
 * @defgroup string Strings
 *
 * Strings represent all text within a Reduct expression, including symbols. A number is a value of its own, so a string
 * never stands in for one.
 *
 * ## Interning
 *
 * Some strings, primarily strings loaded during initial parsing, are "interned", meaning they are stored in a global
 * map to ensure that only one instance of a given string exists at any time. This improves memory usage but primarily
 * it allows us to cache if a string represents a native function, avoiding repeated lookups during execution.
 *
 * @see [Wikipedia String interning](https://en.wikipedia.org/wiki/String_interning)
 *
 * ## Small and Large Strings
 *
 * For small strings, of a length less than `REDUCT_STRING_SMALL_MAX`, the string data is stored directly within the
 * string structure.
 *
 * For larger strings, the data is allocated from a dedicated string stack, with the string referencing this stack to
 * prevent the garbage collector from collecting it.
 *
 * ### Substrings and Superstrings
 *
 * The stack system also allows multiple strings to share the same buffer within a stack.
 *
 * For example, if we wish to create a string containing a substring of a large string, we can simply point to the
 * middle of the existing buffer and reference the same stack.
 *
 * Or, if we wish to create a string that uses another string as a prefix, and that other string happens to be at the
 * end of its stack, we can simply extend the allocation in place and return a new string pointing to the same buffer.
 *
 * @{
 */

#define REDUCT_STRING_MAP_INITIAL 64 ///< The initial size of the string map.
#define REDUCT_STRING_MAP_GROWTH 2   ///< The growth factor of the string map.
#define REDUCT_STRING_SMALL_MAX 16   ///< The maximum length of a small string.

#define REDUCT_STRING_TOMBSTONE ((reduct_string_t*)(uintptr_t)1) ///< Tombstone value for the string map.

#define REDUCT_STRING_INDEX_NONE ((uint32_t)-1) ///< The value of an unindexed string.

/**
 * @brief String lookup flags.
 */
typedef enum
{
    REDUCT_STRING_LOOKUP_NONE = 0,        ///< No flags.
    REDUCT_STRING_LOOKUP_QUOTED = 1 << 0, ///< String should be explicitly quoted.
    REDUCT_STRING_LOOKUP_DECODED = 1 << 1 ///< String text is already decoded and must not be unescaped again.
} reduct_string_lookup_flags_t;

typedef uint8_t reduct_string_flags_t;
#define REDUCT_STRING_FLAG_NONE 0                  ///< No flags.
#define REDUCT_STRING_FLAG_INTRINSIC (1 << 0)      ///< String is known to represent an intrinsic.
#define REDUCT_STRING_FLAG_NATIVE (1 << 1)         ///< String is known to represent a native function.
#define REDUCT_STRING_FLAG_NATIVE_CHECKED (1 << 2) ///< String has been checked for a native function.
#define REDUCT_STRING_FLAG_LARGE (1 << 3)          ///< String has an allocated buffer within a stack.
#define REDUCT_STRING_FLAG_QUOTED (1 << 4)         ///< String is quoted.
#define REDUCT_STRING_FLAG_DECODED \
    (1 << 5) ///< String text is already decoded, it holds characters rather than escape sequences.

/**
 * @brief String structure.
 * @struct reduct_string_t
 */
typedef struct reduct_string
{
    uint32_t length;             ///< The length of the string (must be first, check the `reduct_item_t` structure).
    uint32_t hash;               ///< The hash of the string.
    uint32_t index;              ///< The index within the string map.
    reduct_string_flags_t flags; ///< String flags.
    uint8_t _padding[3];
    char* chars; ///< Pointer to the character data.
    union {
        char smallChars[REDUCT_STRING_SMALL_MAX]; ///< Small string characters, string must not have
                                                  ///< `REDUCT_STRING_FLAG_LARGE`.
        reduct_arena_t*
            arena; ///< The arena that this string was allocated from, string must have `REDUCT_STRING_FLAG_LARGE`.
    };
    reduct_native_fn native;              ///< Cached native function, string must have `REDUCT_STRING_FLAG_NATIVE`.
    reduct_native_intrinsic_fn intrinsic; ///< Cached intrinsic function, string must have `REDUCT_STRING_FLAG_NATIVE`.
} reduct_string_t;

/**
 * @brief Get the item that contains a string.
 *
 * @param _string Pointer to the string.
 * @return Pointer to the containing item.
 */
#define REDUCT_STRING_TO_ITEM(_string) REDUCT_CONTAINER_OF(_string, reduct_item_t, string)

#define REDUCT_FNV_PRIME 16777619U    ///< FNV-1a 32-bit prime.
#define REDUCT_FNV_OFFSET 2166136261U ///< FNV-1a 32-bit offset basis.

/**
 * @brief Global string-related environment structure.
 * @struct reduct_string_global_t
 */
typedef struct
{
    struct reduct_string** map;
    uint32_t size;
    uint32_t capacity;
    uint32_t mask;
    uint32_t tombstones;
    reduct_rwmutex_t mutex;
} reduct_string_global_t;

/**
 * @brief Initialize a global string state.
 *
 * @param global Pointer to the global string state to initialize.
 */
REDUCT_API void reduct_string_global_init(reduct_string_global_t* global);

/**
 * @brief Deinitialize a global string state.
 *
 * @param global Pointer to the global string state to deinitialize.
 */
REDUCT_API void reduct_string_global_deinit(reduct_string_global_t* global);

/**
 * @brief Check if a string equals the given text.
 *
 * @param string Pointer to the string.
 * @param str The string to compare.
 * @param len The length of the string.
 * @return `true` if the string is equal to the string, `false` otherwise.
 */
REDUCT_API bool reduct_string_is_equal(reduct_string_t* string, const char* str, size_t len);

/**
 * @brief Create a string with a reserved size.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param data The raw buffer to create the string from.
 * @param len The length of the buffer.
 * @return A pointer to the string.
 */
REDUCT_API reduct_string_t* reduct_string_new(struct reduct* reduct, size_t len);

/**
 * @brief Create a new string by copying data directly into it.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param data The data to copy.
 * @param len The length of the data.
 * @return A pointer to the new string.
 */
static inline REDUCT_ALWAYS_INLINE reduct_string_t* reduct_string_new_buffer(struct reduct* reduct, const char* data,
    size_t len)
{
    reduct_string_t* string = reduct_string_new(reduct, len);
    memcpy(string->chars, data, len);
    return string;
}

/**
 * @brief Create a new quoted string.
 *
 * @param reduct The Reduct instance.
 * @param len The length of the string.
 * @return A pointer to the new string.
 */
REDUCT_API reduct_string_t* reduct_string_new_quoted(struct reduct* reduct, size_t len);

/**
 * @brief Create a new quoted string by copying data directly into it.
 *
 * @param reduct The Reduct instance.
 * @param str The string to copy, does not need to be null terminated.
 * @param len The number of bytes to copy.
 * @return A pointer to the new string.
 */
static inline REDUCT_ALWAYS_INLINE reduct_string_t* reduct_string_new_buffer_quoted(struct reduct* reduct,
    const char* str, size_t len)
{
    assert(reduct != NULL);
    assert(str != NULL);

    reduct_string_t* string = reduct_string_new_quoted(reduct, len);
    if (len != 0)
    {
        memcpy(string->chars, str, len);
    }
    return string;
}

/**
 * @brief Create a string from a null-terminated C string.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param str The null-terminated string.
 * @return A pointer to the string.
 */
REDUCT_API reduct_string_t* reduct_string_new_cstr(struct reduct* reduct, const char* str);

/**
 * @brief Create a string for an anonymous native function.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param native The native function pointer.
 * @return A pointer to the string.
 */
REDUCT_API reduct_string_t* reduct_string_new_native(struct reduct* reduct, reduct_native_fn native);

/**
 * @brief Lookup an interned string in the Reduct structure.
 *
 * Will create and intern a new string if it does not exist.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param str The string to lookup.
 * @param len The length of the string.
 * @param flags Lookup flags to alter the interning behavior.
 * @return A pointer to the string.
 */
REDUCT_API reduct_string_t* reduct_string_lookup(struct reduct* reduct, const char* str, size_t len,
    reduct_string_lookup_flags_t flags);

/**
 * @brief Retrieve the lookup flags required to lookup this specific string.
 *
 * Really just used to check if a string is quoted or not.
 *
 * @param string The string to check.
 * @return The lookup flags.
 */
REDUCT_API reduct_string_lookup_flags_t reduct_string_get_lookup_flags(reduct_string_t* string);

/**
 * @brief Ensure a string is interned.
 *
 * If the string is already interned, it returns the existing string.
 * If an identical string is already interned, the already interned string is returned.
 * Otherwise, it interns the string and returns it.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param string Pointer to the string to ensure is interned.
 * @return A pointer to the interned string.
 */
static inline REDUCT_ALWAYS_INLINE reduct_string_t* reduct_string_ensure_interned(struct reduct* reduct,
    reduct_string_t* string)
{
    if (REDUCT_LIKELY(string->index != REDUCT_STRING_INDEX_NONE))
    {
        return string;
    }

    return reduct_string_lookup(reduct, string->chars, string->length, reduct_string_get_lookup_flags(string));
}

/**
 * @brief Cache whether a string is a native function.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param string Pointer to the string.
 */
REDUCT_API void reduct_string_check_native(struct reduct* reduct, reduct_string_t* string);

/**
 * @brief Retain a string, preventing it from being collected by the garbage collector.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param string Pointer to the string, can be `NULL`.
 */
REDUCT_API void reduct_string_retain(struct reduct* reduct, reduct_string_t* string);

/**
 * @brief Release a string, potentially allowing the garbage collector to collect it.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param string Pointer to the string, can be `NULL`.
 */
REDUCT_API void reduct_string_release(struct reduct* reduct, reduct_string_t* string);

/**
 * @brief Check if a string is an intrinsic.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param string Pointer to the string.
 * @return `true` if the string is an intrinsic, `false` otherwise.
 */
static inline REDUCT_ALWAYS_INLINE bool reduct_string_is_intrinsic(struct reduct* reduct, reduct_string_t* string)
{
    if (REDUCT_UNLIKELY(!(string->flags & REDUCT_STRING_FLAG_NATIVE_CHECKED)))
    {
        reduct_string_check_native(reduct, string);
    }
    return (string->flags & REDUCT_STRING_FLAG_INTRINSIC) != 0;
}

/**
 * @brief Check if a string is a native function.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param string Pointer to the string.
 * @return `true` if the string is a native function, `false` otherwise.
 */
static inline bool reduct_string_is_native(struct reduct* reduct, reduct_string_t* string)
{
    if (REDUCT_UNLIKELY(!(string->flags & REDUCT_STRING_FLAG_NATIVE_CHECKED)))
    {
        reduct_string_check_native(reduct, string);
    }
    return (string->flags & REDUCT_STRING_FLAG_NATIVE) != 0;
}

/**
 * @brief Create a substring of an existing string.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param string Pointer to the source string.
 * @param start The starting index.
 * @param len The length of the substring.
 * @return A pointer to the new string.
 */
REDUCT_API reduct_string_t* reduct_string_substr(struct reduct* reduct, reduct_string_t* string, size_t start,
    size_t len);

/**
 * @brief Create a superstring of an existing string.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param string Pointer to the source string.
 * @param len The new total length.
 * @return A pointer to the new string.
 */
REDUCT_API reduct_string_t* reduct_string_superstr(struct reduct* reduct, reduct_string_t* string, size_t len);

/** @} */

#endif

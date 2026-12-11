#ifndef REDUCT_NATIVE_H
#define REDUCT_NATIVE_H 1

#include <reduct/defs.h>
#include <reduct/rvsdg.h>
#include <reduct/sync.h>

struct reduct;
struct reduct_builder;
struct reduct_item;
struct reduct_expr;
struct reduct_string;
struct reduct_native_entry;

/**
 * @file native.h
 * @brief Native function and intrinsic registration.
 * @defgroup native Native Functions and Intrinsics
 *
 * A "native" is a C function that can be called at runtime, each native may have an associated "intrinsic", which is a
 * function that is called during compilation to create the RVSDG representation.
 *
 * Both are stored in a unified hash map keyed by name.
 *
 * @see intrinsic
 *
 * @{
 */

/**
 * @brief Native function registration structure.
 *
 * Describes a named function that may be looked up by name, and the intrinsic that compiles calls to it.
 */
typedef struct reduct_native_def
{
    const char* name;                     ///< The name the function is registered under.
    reduct_native_fn nativeFn;            ///< The function called at runtime, may be `NULL`.
    reduct_native_intrinsic_fn intrinsicFn; ///< The function called during compilation, may be `NULL`.
} reduct_native_def_t;

/**
 * @brief Native function value structure.
 *
 * @struct reduct_native_t
 *
 * A native is a function implemented in C, callable from Reduct. Unlike a closure it carries no captured environment,
 * and unlike a string it carries no text, so it is a value type of its own.
 */
typedef struct reduct_native
{
    uint32_t length;           ///< Always zero, a native has no elements (must be first, see the `reduct_item_t` structure).
    reduct_native_fn function; ///< The C function called when the native is called.
    char* name;                ///< The name of the native, `NULL` if it is anonymous.
    uint32_t nameLength;       ///< The length of the name, zero if it is anonymous.
} reduct_native_t;

/**
 * @brief Get the item that contains a native.
 *
 * @param _native Pointer to the native.
 * @return Pointer to the containing item.
 */
#define REDUCT_NATIVE_TO_ITEM(_native) REDUCT_CONTAINER_OF(_native, reduct_item_t, native)

#define REDUCT_NATIVE_MAP_INITIAL 256 ///< The initial size of the native map.
#define REDUCT_NATIVE_MAP_GROWTH 2    ///< The growth factor of the native map.

/**
 * @brief Global native-related state structure.
 * @struct reduct_native_global_t
 */
typedef struct
{
    struct reduct_native_entry* map; ///< The registry table, private to the native implementation.
    size_t size;
    size_t capacity;
    size_t mask;
    reduct_rwmutex_t mutex;
} reduct_native_global_t;

/**
 * @brief Initialize a global native state.
 *
 * @param global Pointer to the global native state to initialize.
 */
REDUCT_API void reduct_native_global_init(reduct_native_global_t* global);

/**
 * @brief Deinitialize a global native state.
 *
 * @param global Pointer to the global native state to deinitialize.
 */
REDUCT_API void reduct_native_global_deinit(reduct_native_global_t* global);

/**
 * @brief Native map entry.
 */
/**
 * @brief Register native functions.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param array An array of native function definitions.
 * @param count The number of functions in the array.
 */
REDUCT_API void reduct_native_register(struct reduct* reduct, const reduct_native_def_t* array, size_t count);

/**
 * @brief Create a native function value.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param function The C function called when the native is called.
 * @param name The name of the native, or `NULL` to create an anonymous native.
 * @param len The length of the name.
 * @return A pointer to the native.
 */
REDUCT_API reduct_native_t* reduct_native_new(struct reduct* reduct, reduct_native_fn function, const char* name,
    size_t len);

/**
 * @brief The result of resolving a name in the native registry.
 *
 * A registered name may provide a function to call at runtime, an intrinsic that compiles calls to it, or both.
 */
typedef struct reduct_native_resolution
{
    reduct_handle_t native;                ///< The native value, `REDUCT_HANDLE_NONE` if the name has no runtime function.
    reduct_native_intrinsic_fn intrinsic; ///< The intrinsic that compiles calls to the name, `NULL` if it has none.
} reduct_native_resolution_t;

/**
 * @brief Resolve a name to the native registered under it.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param string The name to resolve.
 * @return The value and intrinsic of the name, both absent if the name is not registered.
 */
REDUCT_API reduct_native_resolution_t reduct_native_resolve(struct reduct* reduct, struct reduct_string* string);

/** @} */

#endif

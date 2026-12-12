#ifndef REDUCT_HANDLE_H
#define REDUCT_HANDLE_H 1

#include <reduct/defs.h>
#include <reduct/error.h>
#include <reduct/item.h>
#include <reduct/standard.h>
#include <reduct/string.h>

#include <math.h>

struct reduct;

/**
 * @file handle.h
 * @brief Handle management.
 * @defgroup handle Handle
 *
 * A handle is a lightweight reference to a Reduct item, with the ability to cache a numeric value or reference
 * an item using Tagged Pointers (NaN Boxing).
 *
 * ## 64-bit Handle Bit Layout
 *
 * The top 16 bits are used as a type tag. The remaining 48 bits represent the payload
 * (either a 48-bit pointer or a shifted IEEE 754 double).
 *
 * | Tag (16 bits)   | Payload (48 bits)                 |
 * |-----------------|-----------------------------------|
 * | `0x0000`        | Item Pointer (`reduct_item_t*`)   |
 * | `0x0001`        | `true` (constant)                 |
 * | `0x0002`        | `false` (constant)                |
 * | `0x0003`        | `none` (constant)                 |
 * | `0x0007...FFFF` | Number (Shifted IEEE 754 double)  |
 *
 * @see [Wikipedia Tagged pointer](https://en.wikipedia.org/wiki/Tagged_pointer)
 *
 * @{
 */

/**
 * @brief High-level handle types.
 * @enum reduct_handle_type_t
 */
typedef enum
{
    REDUCT_HANDLE_TYPE_UNSET = 0,  ///< Invalid type.
    REDUCT_HANDLE_TYPE_NUMBER,     ///< Handle is a number.
    REDUCT_HANDLE_TYPE_STRING,     ///< Handle is a reference to a string.
    REDUCT_HANDLE_TYPE_LIST,       ///< Handle is a reference to a list.
    REDUCT_HANDLE_TYPE_FUNCTION,   ///< Handle is a reference to a function.
    REDUCT_HANDLE_TYPE_CLOSURE,    ///< Handle is a reference to a closure.
    REDUCT_HANDLE_TYPE_NATIVE,     ///< Handle is a reference to a native function.
    REDUCT_HANDLE_TYPE_ARENA,      ///< Handle is a reference to an arena.
    REDUCT_HANDLE_TYPE_RVSDG_NODE, ///< Handle is a reference to an IR node.
    REDUCT_HANDLE_TYPE_RVSDG_EDGE, ///< Handle is a reference to an IR edge.
    REDUCT_HANDLE_TYPE_FUTURE,     ///< Handle is a reference to a future.
    REDUCT_HANDLE_TYPE_TRUE,       ///< Handle is the constant true.
    REDUCT_HANDLE_TYPE_FALSE,      ///< Handle is the constant false.
    REDUCT_HANDLE_TYPE_NONE,       ///< Handle is the constant none, an absent value.
    REDUCT_HANDLE_TYPE_UNKNOWN     ///< Handle is corrupt or otherwise invalid.
} reduct_handle_type_t;

#define REDUCT_HANDLE_OFFSET_NUMBER 0x0007000000000000ULL ///< Offset used for encoding doubles.

#define REDUCT_HANDLE_TAG_ITEM 0x0000000000000000ULL ///< Tag for item handles.
#define REDUCT_HANDLE_TAG_TRUE 0x0001000000000000ULL ///< Tag for the constant true.
#define REDUCT_HANDLE_TAG_FALSE 0x0002000000000000ULL ///< Tag for the constant false.
#define REDUCT_HANDLE_TAG_NONE 0x0003000000000000ULL ///< Tag for the constant none, an absent value.

/**
 * @brief The first tag that is falsy.
 */
#define REDUCT_HANDLE_TAG_FALSY_LOW REDUCT_HANDLE_TAG_FALSE

/**
 * @brief The width of the region of handle values which are falsy.
 */
#define REDUCT_HANDLE_FALSY_WIDTH 0x0002000000000000ULL

#define REDUCT_HANDLE_MASK_TAG 0xFFFF000000000000ULL  ///< Mask for handle tag bits.
#define REDUCT_HANDLE_MASK_VAL 0x0000FFFFFFFFFFFFULL  ///< Mask for handle value bits.
#define REDUCT_HANDLE_MASK_PTR REDUCT_HANDLE_MASK_VAL ///< Mask for item pointer bits.

#define REDUCT_HANDLE_NUMBER_WIDTH 64 ///< The bit width used for shift operations on numbers.

/**
 * @brief An unset handle, used to signal the absence of a C-level handle.
 *
 * This is not a valid Reduct value. Use @ref REDUCT_HANDLE_NONE for an absent value.
 */
#define REDUCT_HANDLE_UNSET ((reduct_handle_t){0})

/**
 * @brief Check if a handle is unset.
 *
 * @param _handle The handle.
 * @return Non-zero if the handle is unset, zero otherwise.
 */
#define REDUCT_HANDLE_IS_UNSET(_handle) (((_handle)._value) == 0)

/**
 * @brief Create a handle from a number.
 *
 * @param _val The number value.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_NUMBER(_val) \
    ((reduct_handle_t){((union { \
        double d; \
        uint64_t u; \
    }){.d = (_val)}) \
                           .u + \
        REDUCT_HANDLE_OFFSET_NUMBER})

/**
 * @brief Create a handle from an item pointer.
 *
 * @param _ptr The pointer to the reduct_item_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_ITEM(_ptr) \
    ((reduct_handle_t){REDUCT_HANDLE_TAG_ITEM | ((uintptr_t)(void*)(_ptr) & REDUCT_HANDLE_MASK_PTR)})

/**
 * @brief Create a handle from a string pointer.
 *
 * @param _string The pointer to the reduct_string_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_STRING(_string) REDUCT_HANDLE_FROM_ITEM(REDUCT_STRING_TO_ITEM(_string))

/**
 * @brief Create a handle from a list pointer.
 *
 * @param _list The pointer to the reduct_list_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_LIST(_list) REDUCT_HANDLE_FROM_ITEM(REDUCT_LIST_TO_ITEM(_list))

/**
 * @brief Create a handle from a function pointer.
 *
 * @param _func The pointer to the reduct_function_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_FUNCTION(_func) REDUCT_HANDLE_FROM_ITEM(REDUCT_FUNCTION_TO_ITEM(_func))

/**
 * @brief Create a handle from a closure pointer.
 *
 * @param _closure The pointer to the reduct_closure_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_CLOSURE(_closure) REDUCT_HANDLE_FROM_ITEM(REDUCT_CLOSURE_TO_ITEM(_closure))

/**
 * @brief Create a handle from a native pointer.
 *
 * @param _native The pointer to the reduct_native_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_NATIVE(_native) REDUCT_HANDLE_FROM_ITEM(REDUCT_NATIVE_TO_ITEM(_native))

/**
 * @brief Create a handle from an IR node pointer.
 *
 * @param _node The pointer to the reduct_rvsdg_node_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_RVSDG_NODE(_node) REDUCT_HANDLE_FROM_ITEM(REDUCT_RVSDG_NODE_TO_ITEM(_node))

/**
 * @brief Create a handle from an IR edge pointer.
 *
 * @param _edge The pointer to the reduct_rvsdg_edge_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_RVSDG_EDGE(_edge) REDUCT_HANDLE_FROM_ITEM(REDUCT_RVSDG_EDGE_TO_ITEM(_edge))

/**
 * @brief Create a handle from an IR origin pointer.
 *
 * @param _origin The pointer to the reduct_rvsdg_origin_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_RVSDG_ORIGIN(_origin) REDUCT_HANDLE_FROM_ITEM(REDUCT_RVSDG_ORIGIN_TO_ITEM(_origin))

/**
 * @brief Create a handle from an IR user pointer.
 *
 * @param _user The pointer to the reduct_rvsdg_user_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_RVSDG_USER(_user) REDUCT_HANDLE_FROM_ITEM(REDUCT_RVSDG_USER_TO_ITEM(_user))

/**
 * @brief Create a handle from an IR region pointer.
 *
 * @param _region The pointer to the reduct_rvsdg_region_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_RVSDG_REGION(_region) REDUCT_HANDLE_FROM_ITEM(REDUCT_RVSDG_REGION_TO_ITEM(_region))

/**
 * @brief Create a boolean handle from a C condition.
 *
 * @param _cond The condition to evaluate.
 */
#define REDUCT_HANDLE_FROM_BOOL(_cond) ((_cond) ? REDUCT_HANDLE_TRUE() : REDUCT_HANDLE_FALSE())

/**
 * @brief Create a handle from a future pointer.
 *
 * @param _future The pointer to the reduct_future_t.
 * @return The handle.
 */
#define REDUCT_HANDLE_FROM_FUTURE(_future) REDUCT_HANDLE_FROM_ITEM(REDUCT_FUTURE_TO_ITEM(_future))

/**
 * @brief Check if a handle is a number.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is a number, zero otherwise.
 */
#define REDUCT_HANDLE_IS_NUMBER(_handle) (((_handle)._value) >= REDUCT_HANDLE_OFFSET_NUMBER)

/**
 * @brief Get the high-level type of a handle.
 *
 * @param handle Pointer to the handle.
 * @return The type of the handle.
 */
REDUCT_API reduct_handle_type_t reduct_handle_get_type(reduct_handle_t handle);

/**
 * @brief Get the string name of a handle type.
 *
 * @param type The handle type.
 * @return A constant string representing the type.
 */
REDUCT_API const char* reduct_handle_type_string(reduct_handle_type_t type);

/**
 * @brief Get the string representation of the type of the item referenced by the handle.
 *
 * @param _handle Pointer to the handle.
 * @return The string representation of the item type.
 */
#define REDUCT_HANDLE_GET_TYPE_STRING(_handle) (reduct_handle_type_string(reduct_handle_get_type(_handle)))

/**
 * @brief Check if a handle is empty (an empty list or an empty string).
 *
 * @param _handle Pointer to the handle.
 */
#define REDUCT_HANDLE_IS_EMPTY(_handle) \
    ((REDUCT_HANDLE_IS_LIST(_handle) && REDUCT_HANDLE_TO_LIST(_handle)->length == 0) || \
        (REDUCT_HANDLE_IS_STRING(_handle) && REDUCT_HANDLE_TO_STRING(_handle)->length == 0))

/**
 * @brief Check if a handle is an item.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is an item, zero otherwise.
 */
#define REDUCT_HANDLE_IS_ITEM(_handle) \
    (((_handle)._value) != 0 && (((_handle)._value) & REDUCT_HANDLE_MASK_TAG) == REDUCT_HANDLE_TAG_ITEM)

/**
 * @brief Check if a handle is a string.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is a string, zero otherwise.
 */
#define REDUCT_HANDLE_IS_STRING(_handle) \
    (REDUCT_HANDLE_IS_ITEM(_handle) && REDUCT_HANDLE_TO_ITEM(_handle)->type == REDUCT_ITEM_TYPE_STRING)

/**
 * @brief Check if a handle is a list.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is a list, zero otherwise.
 */
#define REDUCT_HANDLE_IS_LIST(_handle) \
    (REDUCT_HANDLE_IS_ITEM(_handle) && REDUCT_HANDLE_TO_ITEM(_handle)->type == REDUCT_ITEM_TYPE_LIST)

/**
 * @brief Check if a handle is a function.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is a function, zero otherwise.
 */
#define REDUCT_HANDLE_IS_FUNCTION(_handle) \
    (REDUCT_HANDLE_IS_ITEM(_handle) && REDUCT_HANDLE_TO_ITEM(_handle)->type == REDUCT_ITEM_TYPE_FUNCTION)

/**
 * @brief Check if a handle is a closure.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is a closure, zero otherwise.
 */
#define REDUCT_HANDLE_IS_CLOSURE(_handle) \
    (REDUCT_HANDLE_IS_ITEM(_handle) && REDUCT_HANDLE_TO_ITEM(_handle)->type == REDUCT_ITEM_TYPE_CLOSURE)

/**
 * @brief Check if a handle is an IR node.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is an IR node, zero otherwise.
 */
#define REDUCT_HANDLE_IS_RVSDG_NODE(_handle) \
    (REDUCT_HANDLE_IS_ITEM(_handle) && REDUCT_HANDLE_TO_ITEM(_handle)->type == REDUCT_ITEM_TYPE_RVSDG_NODE)

/**
 * @brief Check if a handle is an IR edge.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is an IR edge, zero otherwise.
 */
#define REDUCT_HANDLE_IS_RVSDG_EDGE(_handle) \
    (REDUCT_HANDLE_IS_ITEM(_handle) && REDUCT_HANDLE_TO_ITEM(_handle)->type == REDUCT_ITEM_TYPE_RVSDG_EDGE)

/**
 * @brief Check if a handle is an IR origin.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is an IR origin, zero otherwise.
 */
#define REDUCT_HANDLE_IS_RVSDG_ORIGIN(_handle) \
    (REDUCT_HANDLE_IS_ITEM(_handle) && REDUCT_HANDLE_TO_ITEM(_handle)->type == REDUCT_ITEM_TYPE_RVSDG_ORIGIN)

/**
 * @brief Check if a handle is an IR user.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is an IR user, zero otherwise.
 */
#define REDUCT_HANDLE_IS_RVSDG_USER(_handle) \
    (REDUCT_HANDLE_IS_ITEM(_handle) && REDUCT_HANDLE_TO_ITEM(_handle)->type == REDUCT_ITEM_TYPE_RVSDG_USER)

/**
 * @brief Check if a handle is a future.
 *
 * @param _handle Pointer to the handle.
 */
#define REDUCT_HANDLE_IS_FUTURE(_handle) \
    (REDUCT_HANDLE_IS_ITEM(_handle) && REDUCT_HANDLE_TO_ITEM(_handle)->type == REDUCT_ITEM_TYPE_FUTURE)

/**
 * @brief Check if a handle is a lambda.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is a lambda, zero otherwise.
 */
#define REDUCT_HANDLE_IS_LAMBDA(_handle) (REDUCT_HANDLE_IS_FUNCTION(_handle) || REDUCT_HANDLE_IS_CLOSURE(_handle))

/**
 * @brief Check if a handle is a native function.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is a native function, zero otherwise.
 */
#define REDUCT_HANDLE_IS_NATIVE(_handle) \
    (REDUCT_HANDLE_IS_ITEM(_handle) && REDUCT_HANDLE_TO_ITEM(_handle)->type == REDUCT_ITEM_TYPE_NATIVE)

/**
 * @brief Check if a handle is callable.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is callable, zero otherwise.
 */
#define REDUCT_HANDLE_IS_CALLABLE(_handle) (REDUCT_HANDLE_IS_LAMBDA(_handle) || REDUCT_HANDLE_IS_NATIVE(_handle))

/**
 * @brief Get the number value of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The number value.
 */
#define REDUCT_HANDLE_TO_NUMBER(_handle) \
    (((union { \
        uint64_t u; \
        double d; \
    }){.u = ((_handle)._value) - REDUCT_HANDLE_OFFSET_NUMBER}) \
            .d)

/**
 * @brief Get the item pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The item pointer.
 */
#define REDUCT_HANDLE_TO_ITEM(_handle) ((reduct_item_t*)(void*)(((_handle)._value) & REDUCT_HANDLE_MASK_PTR))

/**
 * @brief Get the source site of the item a handle refers to.
 *
 * @param _handle The handle.
 * @return The site of the item, or `REDUCT_SITE_NONE`.
 */
static inline reduct_site_t reduct_handle_get_site(reduct_handle_t _handle)
{
    if (!REDUCT_HANDLE_IS_ITEM(_handle))
    {
        return REDUCT_SITE_NONE;
    }

    return REDUCT_HANDLE_TO_ITEM(_handle)->site;
}

/**
 * @brief Get the string pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The string pointer.
 */
#define REDUCT_HANDLE_TO_STRING(_handle) (&REDUCT_HANDLE_TO_ITEM(_handle)->string)

/**
 * @brief Get the list pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The list pointer.
 */
#define REDUCT_HANDLE_TO_LIST(_handle) (&REDUCT_HANDLE_TO_ITEM(_handle)->list)

/**
 * @brief Get the function pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The function pointer.
 */
#define REDUCT_HANDLE_TO_FUNCTION(_handle) (&REDUCT_HANDLE_TO_ITEM(_handle)->function)

/**
 * @brief Get the closure pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The closure pointer.
 */
#define REDUCT_HANDLE_TO_CLOSURE(_handle) (&REDUCT_HANDLE_TO_ITEM(_handle)->closure)

/**
 * @brief Get the native pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The native pointer.
 */
#define REDUCT_HANDLE_TO_NATIVE(_handle) (&REDUCT_HANDLE_TO_ITEM(_handle)->native)

/**
 * @brief Get the IR node pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The IR node pointer.
 */
#define REDUCT_HANDLE_TO_RVSDG_NODE(_handle) (&REDUCT_HANDLE_TO_ITEM(_handle)->rvsdgNode)

/**
 * @brief Get the IR edge pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The IR edge pointer.
 */
#define REDUCT_HANDLE_TO_RVSDG_EDGE(_handle) (&REDUCT_HANDLE_TO_ITEM(_handle)->rvsdgEdge)

/**
 * @brief Get the IR origin pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The IR origin pointer.
 */
#define REDUCT_HANDLE_TO_RVSDG_ORIGIN(_handle) (&REDUCT_HANDLE_TO_ITEM(_handle)->rvsdgOrigin)

/**
 * @brief Get the IR user pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The IR user pointer.
 */
#define REDUCT_HANDLE_TO_RVSDG_USER(_handle) (&REDUCT_HANDLE_TO_ITEM(_handle)->rvsdgUser)

/**
 * @brief Get the future pointer of a handle.
 *
 * @param _handle Pointer to the handle.
 */
#define REDUCT_HANDLE_TO_FUTURE(_handle) (&REDUCT_HANDLE_TO_ITEM(_handle)->future)

/**
 * @brief Get the boolean value of a handle.
 *
 * @param _handle Pointer to the handle.
 * @return The boolean value.
 */
#define REDUCT_HANDLE_TO_BOOL(_handle) (REDUCT_HANDLE_IS_TRUTHY(_handle) ? true : false)

/**
 * @brief Create a list handle.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _length The length of the list.
 */
#define REDUCT_HANDLE_CREATE_LIST(_reduct, _length) REDUCT_HANDLE_FROM_LIST(reduct_list_new(_reduct, _length))

/**
 * @brief Create a list handle from an array of handles.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _count The number of handles.
 * @param _handles The array of handles.
 */
#define REDUCT_HANDLE_CREATE_HANDLES(_reduct, _count, _handles) \
    REDUCT_HANDLE_FROM_LIST(reduct_list_new_handles(_reduct, _count, _handles))

/**
 * @brief Create a list handle of pairs (key-value) from a variable number of pairs.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _count The number of pairs.
 * @param ... Each pair should be provided as a `(const char*, reduct_handle_t)`.
 */
#define REDUCT_HANDLE_CREATE_ALIST(_reduct, _count, ...) \
    REDUCT_HANDLE_FROM_LIST(reduct_list_new_alist(_reduct, _count, __VA_ARGS__))

/**
 * @brief Create a string handle with a reserved buffer of the given length.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _len The length of the buffer.
 */
#define REDUCT_HANDLE_CREATE_STRING_BUFFER(_reduct, _len) REDUCT_HANDLE_FROM_STRING(reduct_string_new(_reduct, _len))

/**
 * @brief Create a string handle from a string.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _str The null-terminated string.
 */
#define REDUCT_HANDLE_CREATE_STRING(_reduct, _str) \
    REDUCT_HANDLE_FROM_STRING(reduct_string_lookup(_reduct, _str, strlen(_str), REDUCT_STRING_LOOKUP_QUOTED))

/**
 * @brief Create an interned string handle from a string.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _str The null-terminated string.
 */
#define REDUCT_HANDLE_CREATE_SYMBOL(_reduct, _str) \
    REDUCT_HANDLE_FROM_STRING(reduct_string_lookup(_reduct, _str, strlen(_str), REDUCT_STRING_LOOKUP_NONE))

/**
 * @brief Create a native handle from a C function.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _fn The native function pointer.
 */
#define REDUCT_HANDLE_CREATE_NATIVE(_reduct, _fn) REDUCT_HANDLE_FROM_NATIVE(reduct_native_new(_reduct, _fn, NULL, 0))

/**
 * @brief Create a future handle.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _callable The callable handle.
 * @param _argc The number of arguments.
 * @param _argv Pointer to the arguments array.
 */
#define REDUCT_HANDLE_CREATE_FUTURE(_reduct, _callable, _argc, _argv) \
    REDUCT_HANDLE_FROM_FUTURE(reduct_future_new(_reduct, _callable, _argc, _argv))

/**
 * @brief Macro for iterating over all elements in a list handle.
 *
 * @param _handle The reduct_handle_t variable to store each element.
 * @param _list Pointer to the list handle.
 */
#define REDUCT_HANDLE_FOR_EACH(_handle, _list) REDUCT_LIST_FOR_EACH(_handle, REDUCT_HANDLE_TO_LIST(_list))

/**
 * @brief Get the value of the future referenced by the handle or the handle itself.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _handle The handle.
 * @return The result of the future if the handle is a future, otherwise the handle itself.
 */
#define REDUCT_HANDLE_JOIN(_reduct, _handle) \
    (REDUCT_HANDLE_IS_FUTURE(_handle) ? reduct_future_join(_reduct, REDUCT_HANDLE_TO_FUTURE(_handle)) : (_handle))

/**
 * @brief Get the constant true handle.
 */
#define REDUCT_HANDLE_TRUE() ((reduct_handle_t){REDUCT_HANDLE_TAG_TRUE})

/**
 * @brief Get the constant false handle.
 */
#define REDUCT_HANDLE_FALSE() ((reduct_handle_t){REDUCT_HANDLE_TAG_FALSE})

/**
 * @brief Get the constant none handle, which represents an absent value.
 */
#define REDUCT_HANDLE_NONE() ((reduct_handle_t){REDUCT_HANDLE_TAG_NONE})

/**
 * @brief Check if a handle is the constant true.
 */
#define REDUCT_HANDLE_IS_TRUE(_handle) (((_handle)._value) == REDUCT_HANDLE_TAG_TRUE)

/**
 * @brief Check if a handle is the constant false.
 */
#define REDUCT_HANDLE_IS_FALSE(_handle) (((_handle)._value) == REDUCT_HANDLE_TAG_FALSE)

/**
 * @brief Check if a handle is the constant none.
 */
#define REDUCT_HANDLE_IS_NONE(_handle) (((_handle)._value) == REDUCT_HANDLE_TAG_NONE)

/**
 * @brief Check if a handle carries its value in the handle itself rather than in an item.
 *
 * Numbers, true, false and none are all constants.
 */
#define REDUCT_HANDLE_IS_CONSTANT(_handle) \
    (REDUCT_HANDLE_IS_NUMBER(_handle) || REDUCT_HANDLE_IS_TRUE(_handle) || REDUCT_HANDLE_IS_FALSE(_handle) || \
        REDUCT_HANDLE_IS_NONE(_handle))

#define REDUCT_HANDLE_PI() REDUCT_HANDLE_FROM_NUMBER(REDUCT_PI) ///< Constant pi handle.

#define REDUCT_HANDLE_E() REDUCT_HANDLE_FROM_NUMBER(REDUCT_E) ///< Constant e handle.

#define REDUCT_HANDLE_INF() REDUCT_HANDLE_FROM_NUMBER(REDUCT_INF) ///< Constant infinity handle.

#define REDUCT_HANDLE_NAN() REDUCT_HANDLE_FROM_NUMBER(REDUCT_NAN) ///< Constant not a number handle.

/**
 * @brief Compare two handles using a given operator with a fast path for numbers.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _a The first handle.
 * @param _b The second handle.
 * @param _op The comparison operator (e.g., <, >, <=, >=, etc.).
 * @return The result of the comparison.
 */
#define REDUCT_HANDLE_COMPARE_FAST(_reduct, _a, _b, _op) \
    (REDUCT_LIKELY((_a)._value >= REDUCT_HANDLE_OFFSET_NUMBER && (_b)._value >= REDUCT_HANDLE_OFFSET_NUMBER) \
            ? (REDUCT_HANDLE_TO_NUMBER(_a) _op REDUCT_HANDLE_TO_NUMBER(_b)) \
            : (reduct_handle_compare(_reduct, (_a), (_b)) _op 0))

/**
 * @brief Perform an arithmetic operation on two handles with a fast path for numbers.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _a The target handle.
 * @param _b The first handle.
 * @param _c The second handle.
 * @param _op The arithmetic operator, (e.g., +, -, *, etc.)
 */
#define REDUCT_HANDLE_ARITHMETIC_FAST(_reduct, _a, _b, _c, _op) \
    do \
    { \
        double _bv, _cv; \
        reduct_handle_require_numbers((_reduct), (_b), (_c), &_bv, &_cv); \
        *(_a) = REDUCT_HANDLE_FROM_NUMBER(_bv _op _cv); \
    } while (0)

/**
 * @brief Perform a division operation on two handles with a fast path for numbers.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _a The target handle.
 * @param _b The dividend handle.
 * @param _c The divisor handle.
 */
#define REDUCT_HANDLE_DIV_FAST(_reduct, _a, _b, _c) \
    do \
    { \
        double _bv, _cv; \
        reduct_handle_require_numbers((_reduct), (_b), (_c), &_bv, &_cv); \
        if (REDUCT_UNLIKELY(_cv == 0.0)) \
        { \
            REDUCT_ERROR_THROW(_reduct, "division by zero"); \
        } \
        *(_a) = REDUCT_HANDLE_FROM_NUMBER(_bv / _cv); \
    } while (0)

/**
 * @brief Perform a modulo operation on two handles with a fast path for numbers.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _a The target handle.
 * @param _b The dividend handle.
 * @param _c The divisor handle.
 */
#define REDUCT_HANDLE_MOD_FAST(_reduct, _a, _b, _c) \
    do \
    { \
        double _bv, _cv; \
        reduct_handle_require_numbers((_reduct), (_b), (_c), &_bv, &_cv); \
        if (REDUCT_UNLIKELY(_cv == 0.0)) \
        { \
            REDUCT_ERROR_THROW(_reduct, "division by zero"); \
        } \
        *(_a) = REDUCT_HANDLE_FROM_NUMBER(fmod(_bv, _cv)); \
    } while (0)

/**
 * @brief Perform a bitwise operation on two handles with a fast path for numbers.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _a The target handle.
 * @param _b The first handle.
 * @param _c The second handle.
 * @param _op The bitwise operator, (e.g., &, |, ^, etc.)
 */
#define REDUCT_HANDLE_BITWISE_FAST(_reduct, _a, _b, _c, _op) \
    do \
    { \
        double _bv, _cv; \
        reduct_handle_require_numbers((_reduct), (_b), (_c), &_bv, &_cv); \
        *(_a) = REDUCT_HANDLE_FROM_NUMBER((double)((int64_t)_bv _op(int64_t) _cv)); \
    } while (0)

/**
 * @brief Check if a handle is truthy.
 * 
 * @note This works since values smaller than `REDUCT_HANDLE_TAG_FALSY_LOW` will underflow to a huge value while values larger than `REDUCT_HANDLE_TAG_FALSY_LOW` will remain higher than `REDUCT_HANDLE_FALSY_WIDTH`.
 *
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is truthy, zero otherwise.
 */
#define REDUCT_HANDLE_IS_TRUTHY(_handle) \
    (((_handle)._value - REDUCT_HANDLE_TAG_FALSY_LOW) >= REDUCT_HANDLE_FALSY_WIDTH)

/**
 * @brief Check if a handle is falsy.
 *
 * @see REDUCT_HANDLE_IS_TRUTHY()
 * 
 * @param _handle Pointer to the handle.
 * @return Non-zero if the handle is falsy, zero otherwise.
 */
#define REDUCT_HANDLE_IS_FALSY(_handle) \
    (((_handle)._value - REDUCT_HANDLE_TAG_FALSY_LOW) < REDUCT_HANDLE_FALSY_WIDTH)

/**
 * @brief Retain a handle, preventing its referenced item from being collected by the garbage collector.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _handle Pointer to the handle.
 */
#define REDUCT_HANDLE_RETAIN(_reduct, _handle) \
    do \
    { \
        reduct_handle_t _h = (_handle); \
        if (REDUCT_HANDLE_IS_ITEM(_h)) \
        { \
            reduct_item_retain(REDUCT_HANDLE_TO_ITEM(_h)); \
        } \
    } while (0)

/**
 * @brief Release a handle, allowing its referenced item to be collected by the garbage collector.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _handle The handle.
 */
#define REDUCT_HANDLE_RELEASE(_reduct, _handle) \
    do \
    { \
        reduct_handle_t _h = (_handle); \
        if (REDUCT_HANDLE_IS_ITEM(_h)) \
        { \
            reduct_item_release(REDUCT_HANDLE_TO_ITEM(_h)); \
        } \
    } while (0)

/**
 * @brief Free the item that a handle is referencing.
 *
 * Intended to be used by the GC or when it is known that a handle has no more users and its item was allocated by the
 * current thread.
 *
 * @param _reduct Pointer to the Reduct structure.
 * @param _handle The handle to the item.
 */
#define REDUCT_HANDLE_FREE(_reduct, _handle) \
    do \
    { \
        reduct_handle_t _h = (_handle); \
        if (REDUCT_HANDLE_IS_ITEM(_h)) \
        { \
            reduct_item_free((_reduct), REDUCT_HANDLE_TO_ITEM(_h)); \
        } \
    } while (0)

/**
 * @brief Ensure that a handle is a list or a string and return the pointer.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param handle The handle.
 * @return The item pointer.
 */
static inline REDUCT_ALWAYS_INLINE struct reduct_item* reduct_handle_as_item(struct reduct* reduct,
    reduct_handle_t handle)
{
    if (REDUCT_UNLIKELY(!REDUCT_HANDLE_IS_ITEM(handle)))
    {
        REDUCT_ERROR_THROW(reduct, "expected a list or a string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
    }

    return REDUCT_HANDLE_TO_ITEM(handle);
}

/**
 * @brief Retrieve the number of the handle, throwing an error if it does not hold one.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param handle The handle.
 * @return The number value.
 */
static inline REDUCT_ALWAYS_INLINE double reduct_handle_require_number(struct reduct* reduct, reduct_handle_t handle)
{
    if (REDUCT_LIKELY(REDUCT_HANDLE_IS_NUMBER(handle)))
    {
        return REDUCT_HANDLE_TO_NUMBER(handle);
    }

    if (REDUCT_HANDLE_IS_STRING(handle))
    {
        reduct_string_t* string = REDUCT_HANDLE_TO_STRING(handle);
        REDUCT_ERROR_THROW_AT(reduct, handle, "expected a number, got '%.*s'", (int)string->length, string->chars);
    }

    REDUCT_ERROR_THROW_AT(reduct, handle, "expected a number, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
}

/**
 * @brief Retrieve the numbers of two handles, throwing an error if either does not hold one.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param a The first handle.
 * @param b The second handle.
 * @param aNum Where to store the value of `a`.
 * @param bNum Where to store the value of `b`.
 */
static inline REDUCT_ALWAYS_INLINE void reduct_handle_require_numbers(struct reduct* reduct, reduct_handle_t a,
    reduct_handle_t b, double* aNum, double* bNum)
{
    if (REDUCT_LIKELY(REDUCT_HANDLE_IS_NUMBER(a) && REDUCT_HANDLE_IS_NUMBER(b)))
    {
        *aNum = REDUCT_HANDLE_TO_NUMBER(a);
        *bNum = REDUCT_HANDLE_TO_NUMBER(b);
        return;
    }

    *aNum = reduct_handle_require_number(reduct, a);
    *bNum = reduct_handle_require_number(reduct, b);
}

/**
 * @brief Retrieve the string pointer of the handle.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param handle The handle.
 * @return The string pointer.
 */
static inline REDUCT_ALWAYS_INLINE reduct_string_t* reduct_handle_as_string(struct reduct* reduct,
    reduct_handle_t handle)
{
    reduct_item_t* item = reduct_handle_as_item(reduct, handle);
    REDUCT_ERROR_ASSERT(reduct, item->type == REDUCT_ITEM_TYPE_STRING, "expected string");
    return &item->string;
}

/**
 * @brief Check if two items are exactly equal string-wise or structurally.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param a The first handle.
 * @param b The second handle.
 * @return `true` if the items are strictly equal, `false` otherwise.
 */
REDUCT_API bool reduct_handle_is_equal(struct reduct* reduct, reduct_handle_t a, reduct_handle_t b);

/**
 * @brief Compare two items for ordering (less than, equal, or greater than).
 *
 * Useful for sorting or range checks.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param a The first handle.
 * @param b The second handle.
 * @return A negative value if a < b, zero if a == b, and a positive value if a > b.
 */
REDUCT_API int64_t reduct_handle_compare(struct reduct* reduct, reduct_handle_t a, reduct_handle_t b);

/**
 * @brief Get the string pointer and length from a string handle.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param handle The handle to the string.
 * @param outStr Pointer to store the string pointer, not `NULL` terminated.
 * @param outLen Pointer to store the string length.
 */
REDUCT_API void reduct_handle_string_data(struct reduct* reduct, reduct_handle_t handle, const char** outStr,
    size_t* outLen);

/**
 * @brief Get the element at the specified index from a list or string handle.
 *
 * For lists, returns the nth element. For strings, returns the nth character as a string handle.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param handle The handle.
 * @param index The index.
 * @return The element handle.
 */
REDUCT_API reduct_handle_t reduct_handle_nth(struct reduct* reduct, reduct_handle_t handle, size_t index);

/**
 * @brief Get the length of a handle (list elements or string characters).
 *
 * @param reduct Pointer to the Reduct structure.
 * @param handle The handle.
 * @return The length.
 */
REDUCT_API size_t reduct_handle_len(struct reduct* reduct, reduct_handle_t handle);

/**
 * @brief Check if a string handle is equal to a string.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param handle The string handle.
 * @param str The string to compare.
 * @return `true` if the string is equal to the string, `false` otherwise.
 */
REDUCT_API bool reduct_handle_is_str(struct reduct* reduct, reduct_handle_t handle, const char* str);

/** @} */

#endif

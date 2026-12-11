#ifndef REDUCT_STANDARD_H
#define REDUCT_STANDARD_H 1

#include <reduct/defs.h>

/**
 * @file standard.h
 * @brief Built-in library registration.
 * @defgroup stdlib Stdlib
 *
 * The standard library provides a set of pre-defined native functions for use in Reduct expressions.
 *
 * @see native
 *
 * @{
 */

/**
 * @brief Built-in library sets.
 */
typedef enum
{
    REDUCT_STANDARD_STATE = (1 << 0),
    REDUCT_STANDARD_ERROR = (1 << 1),
    REDUCT_STANDARD_HIGHER_ORDER = (1 << 2),
    REDUCT_STANDARD_SEQUENCES = (1 << 3),
    REDUCT_STANDARD_STRING = (1 << 4),
    REDUCT_STANDARD_INTROSPECTION = (1 << 5),
    REDUCT_STANDARD_TYPE_CASTING = (1 << 6),
    REDUCT_STANDARD_SYSTEM = (1 << 7),
    REDUCT_STANDARD_MATH = (1 << 8),
    REDUCT_STANDARD_IO = (1 << 9),
    REDUCT_STANDARD_ALL = 0xFFFF,
} reduct_standard_sets_t;

struct reduct;

/**
 * @brief Register a set from the standard library to the Reduct instance.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param sets The sets to register.
 */
REDUCT_API void reduct_standard_register(struct reduct* reduct, reduct_standard_sets_t sets);

/** @} */

#endif

#ifndef REDUCT_FUNCTION_H
#define REDUCT_FUNCTION_H 1

#include <reduct/defs.h>
#include <reduct/inst.h>
#include <reduct/module.h>
#include <reduct/optimize.h>
#include <reduct/site.h>

#include <assert.h>
#include <stdlib.h>

struct reduct;
struct reduct_item;
struct reduct_string;

/**
 * @file function.h
 * @brief Compiled function
 * @defgroup function Reduct function
 *
 * A reduct function is a sequence of instructions and an associated constant pool that can be executed by the Reduct
 * virtual machine.
 *
 * ## Constants Template
 *
 * A function's constant template is split into two contiguous regions and describe how a closures constant pool should
 * be created.
 *
 * The inital `captureCount` number of constant slots are for captured variables and are specified in the same order as
 * the RVSDG lambda nodes inputs. These are not actually stored physically within the function but instead will be
 * created as empty constants within created closures which are then filled using capture opcodes.
 *
 * After the captured constants are a `constantCount` number of static constants which will be copied into the closure's
 * constant pool.
 *
 * @{
 */

/**
 * @brief Function flags.
 * @typedef reduct_function_flags_t
 */
typedef enum reduct_function_flags
{
    REDUCT_FUNCTION_FLAG_NONE = 0,
    REDUCT_FUNCTION_FLAG_VARIADIC = 1 << 0,  ///< Function accepts variadic arguments.
    REDUCT_FUNCTION_FLAG_OPTIMIZED = 1 << 1, ///< Function has been optimized.
} reduct_function_flags_t;

/**
 * @brief Compiled function structure.
 * @struct reduct_function_t
 */
typedef struct reduct_function
{
    uint32_t instCount;            ///< Number of instructions.
    uint32_t instCapacity;         ///< Capacity of the instruction array.
    reduct_inst_t* insts;          ///< An array of instructions.
    reduct_site_t* sources;        ///< The source site of each instruction, parallel to `insts`.
    reduct_handle_t* constants;    ///< Static constant values. Slot `i` is `captureCount + i`.
    uint16_t constantCount;        ///< Number of static constants.
    uint16_t constantCapacity;     ///< Capacity of the constants array.
    uint16_t captureCount;         ///< Number of captured-variable slots.
    uint16_t registerCount;        ///< The number of registers the function uses.
    uint8_t arity;                 ///< The number of arguments the function expects.
    reduct_function_flags_t flags; ///< The function flags.
} reduct_function_t;

/**
 * @brief Get the item that contains a function.
 *
 * @param _function Pointer to the function.
 * @return Pointer to the containing item.
 */
#define REDUCT_FUNCTION_TO_ITEM(_function) REDUCT_CONTAINER_OF(_function, reduct_item_t, function)

/**
 * @brief Initialize a function structure.
 *
 * @param func The function to initialize.
 */
REDUCT_API void reduct_function_init(reduct_function_t* func);

/**
 * @brief Create a new function.
 *
 * @param reduct Pointer to the Reduct structure.
 * @return A pointer to the newly allocated function.
 */
REDUCT_API reduct_function_t* reduct_function_new(struct reduct* reduct);

/**
 * @brief Grow the instruction buffer.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param func The function to grow.
 */
REDUCT_API void reduct_function_grow(struct reduct* reduct, reduct_function_t* func);

/**
 * @brief Emit an instruction to the function.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param func The function to emit to.
 * @param inst The instruction to emit.
 * @param site The source site the instruction was generated from.
 */
static inline void reduct_function_emit(struct reduct* reduct, reduct_function_t* func, reduct_inst_t inst,
    reduct_site_t site)
{
    assert(reduct != NULL);
    assert(func != NULL);
    if (func->instCount >= func->instCapacity)
    {
        reduct_function_grow(reduct, func);
    }
    func->sources[func->instCount] = site;
    func->insts[func->instCount++] = inst;
}

/**
 * @brief Get the site of the instruction a pointer points into.
 *
 * @note The instruction pointer of a frame points at the instruction after the one being executed, so the site is
 * looked up for the instruction before it.
 *
 * @param func The function the pointer points into.
 * @param ip The instruction pointer, may point one past the end of the function.
 * @return The site of the instruction, or `REDUCT_SITE_NONE`.
 */
static inline reduct_site_t reduct_function_get_site(const reduct_function_t* func, const reduct_inst_t* ip)
{
    assert(func != NULL);

    if (func->sources == NULL || ip <= func->insts)
    {
        return REDUCT_SITE_NONE;
    }

    size_t index = (size_t)(ip - func->insts - 1);
    if (index >= func->instCount)
    {
        return REDUCT_SITE_NONE;
    }

    return func->sources[index];
}

/**
 * @brief Set the number of captured variables for a function.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param func The function to modify.
 * @param captureCount The new number of captured variables.
 */
REDUCT_API void reduct_function_set_capture_count(struct reduct* reduct, reduct_function_t* func,
    uint16_t captureCount);

/**
 * @brief Add a static constant to the function's template, returning its index.
 *
 * Will return the index of an existing identical constant if found.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param func The function.
 * @param handle The value to add.
 * @return The index in the constant pool.
 */
REDUCT_API reduct_const_t reduct_function_add_constant(struct reduct* reduct, reduct_function_t* func,
    reduct_handle_t handle);

/**
 * @brief Retain a function, preventing it from being collected by the garbage collector.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param function Pointer to the function, can be `NULL`.
 */
REDUCT_API void reduct_function_retain(struct reduct* reduct, reduct_function_t* function);

/**
 * @brief Release a function, potentially allowing the garbage collector to collect it.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param function Pointer to the function, can be `NULL`.
 */
REDUCT_API void reduct_function_release(struct reduct* reduct, reduct_function_t* function);

/** @} */

#endif

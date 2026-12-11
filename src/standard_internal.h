#ifndef REDUCT_STANDARD_INTERNAL_H
#define REDUCT_STANDARD_INTERNAL_H 1

#include <reduct/item.h>

/**
 * @file standard_internal.h
 * @brief Natives that the optimizer recognizes.
 *
 * The natives themselves are private to standard.c. However, the optimizer is able to recognize some of them via a
 * pointer comparison for folding, as such they are listed here.
 *
 */

reduct_handle_t reduct_standard_merge(reduct_t* reduct, size_t argc, reduct_handle_t* argv);

reduct_handle_t reduct_standard_get_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv);

reduct_handle_t reduct_standard_assoc_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv);

reduct_handle_t reduct_standard_dissoc_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv);

reduct_handle_t reduct_standard_update_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv);

reduct_handle_t reduct_standard_keys(reduct_t* reduct, size_t argc, reduct_handle_t* argv);

reduct_handle_t reduct_standard_nth(reduct_t* reduct, size_t argc, reduct_handle_t* argv);

/** @} */

#endif

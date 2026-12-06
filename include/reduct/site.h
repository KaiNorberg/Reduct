#ifndef REDUCT_SITE_H
#define REDUCT_SITE_H 1

#include <reduct/defs.h>
#include <reduct/module.h>

struct reduct;
struct reduct_item;

/**
 * @file site.h
 * @brief Source sites.
 * @defgroup site Site
 *
 * A site describes the origin of an item from a source text by storing the id of the module whose buffer it belongs to
 * and a byte offset within that buffer.
 *
 * Sites are primarily used to store where an item originated for error reporting.
 *
 * @{
 */

/**
 * @brief Source site structure.
 * @struct reduct_site_t
 */
typedef struct reduct_site
{
    uint32_t offset;             ///< The byte offset within the module's buffer.
    reduct_module_id_t moduleId; ///< The ID of the module the site belongs to, or `REDUCT_MODULE_ID_NONE`.
} reduct_site_t;

/**
 * @brief A site that does not point at any source text.
 */
#define REDUCT_SITE_NONE ((reduct_site_t){.offset = 0, .moduleId = REDUCT_MODULE_ID_NONE})

/**
 * @brief Check if a site points at any source text.
 *
 * @param site The site to check.
 * @return True if the site does not point anywhere.
 */
REDUCT_API bool reduct_site_is_none(reduct_site_t site);

/**
 * @brief Get the site an item was created from.
 *
 * @note Items created by the parser carry the site of the text they were parsed from, items created by the evaluator
 * carry the site of the instruction that created them, and items created by natives or the garbage collector carry no
 * site.
 *
 * @param item Pointer to the item, may be NULL.
 * @return The site of the item, or `REDUCT_SITE_NONE`.
 */
REDUCT_API reduct_site_t reduct_site_from_item(const struct reduct_item* item);

/**
 * @brief Get the site of the instruction an evaluation frame is currently executing.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param frameIndex The index of the frame, the topmost frame is `frameCount - 1`.
 * @return The site of the executing instruction, or `REDUCT_SITE_NONE`.
 */
REDUCT_API reduct_site_t reduct_site_from_frame(struct reduct* reduct, size_t frameIndex);

/**
 * @brief Get the length of the source region a site points at.
 *
 * The length is derived from the text itself, a parenthesized expression is as long as its matching parenthesis, a
 * string as long as its closing quote and any other item as long as its token.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param site The site to measure.
 * @return The length of the region in bytes, or 0 if the site points at nothing.
 */
REDUCT_API size_t reduct_site_get_length(struct reduct* reduct, reduct_site_t site);

/**
 * @brief Get the row and column a site points at.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param site The site to locate.
 * @param row Pointer to the row variable, set to 1 if the site points at nothing.
 * @param column Pointer to the column variable, set to 1 if the site points at nothing.
 */
REDUCT_API void reduct_site_get_row_column(struct reduct* reduct, reduct_site_t site, size_t* row, size_t* column);

/** @} */

#endif

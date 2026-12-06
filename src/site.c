#include <reduct/closure.h>
#include <reduct/core.h>
#include <reduct/error.h>
#include <reduct/eval.h>
#include <reduct/function.h>
#include <reduct/item.h>
#include <reduct/module.h>
#include <reduct/site.h>

#include <assert.h>

static inline size_t reduct_site_scan_length(const char* ptr, const char* end)
{
    if (ptr >= end)
    {
        return 0;
    }

    if (*ptr == '(')
    {
        size_t depth = 0;
        bool inString = false;
        const char* current = ptr;
        while (current < end)
        {
            if (*current == '\\' && current + 1 < end)
            {
                current += 2;
                continue;
            }
            if (*current == '"')
            {
                inString = !inString;
            }
            else if (!inString)
            {
                if (*current == '(')
                {
                    depth++;
                }
                else if (*current == ')')
                {
                    depth--;
                    if (depth == 0)
                    {
                        current++;
                        break;
                    }
                }
            }
            current++;
        }
        return (size_t)(current - ptr);
    }
    else if (*ptr == '"')
    {
        const char* current = ptr + 1;
        while (current < end)
        {
            if (*current == '\\' && current + 1 < end)
            {
                current += 2;
                continue;
            }
            if (*current == '"')
            {
                current++;
                break;
            }
            current++;
        }
        return (size_t)(current - ptr);
    }

    const char* current = ptr;
    while (current < end && *current != ' ' && *current != '\t' && *current != '\n' && *current != '\r' &&
        *current != '(' && *current != ')')
    {
        current++;
    }
    return (size_t)(current - ptr);
}

REDUCT_API bool reduct_site_is_none(reduct_site_t site)
{
    return site.moduleId == REDUCT_MODULE_ID_NONE;
}

REDUCT_API reduct_site_t reduct_site_from_item(const reduct_item_t* item)
{
    if (item == NULL)
    {
        return REDUCT_SITE_NONE;
    }

    return item->site;
}

REDUCT_API reduct_site_t reduct_site_from_frame(reduct_t* reduct, size_t frameIndex)
{
    assert(reduct != NULL);

    if (frameIndex >= reduct->eval.frameCount)
    {
        return REDUCT_SITE_NONE;
    }

    reduct_eval_frame_t* frame = &reduct->eval.frames[frameIndex];
    if (frame->closure == NULL || frame->closure->function == NULL)
    {
        return REDUCT_SITE_NONE;
    }

    return reduct_function_get_site(frame->closure->function, frame->ip);
}

REDUCT_API size_t reduct_site_get_length(reduct_t* reduct, reduct_site_t site)
{
    assert(reduct != NULL);

    if (reduct_site_is_none(site))
    {
        return 0;
    }

    reduct_module_t* module = reduct_module_lookup(reduct, site.moduleId);
    if (module == NULL || site.offset >= (size_t)(module->end - module->buffer))
    {
        return 0;
    }

    return reduct_site_scan_length(module->buffer + site.offset, module->end);
}

REDUCT_API void reduct_site_get_row_column(reduct_t* reduct, reduct_site_t site, size_t* row, size_t* column)
{
    assert(reduct != NULL);
    assert(row != NULL);
    assert(column != NULL);

    *row = 1;
    *column = 1;

    if (reduct_site_is_none(site))
    {
        return;
    }

    reduct_module_t* module = reduct_module_lookup(reduct, site.moduleId);
    if (module == NULL)
    {
        return;
    }

    size_t length = (size_t)(module->end - module->buffer);
    size_t offset = site.offset < length ? site.offset : length;

    for (const char* current = module->buffer; current < module->buffer + offset; current++)
    {
        if (*current == '\n')
        {
            (*row)++;
            *column = 1;
        }
        else
        {
            (*column)++;
        }
    }
}

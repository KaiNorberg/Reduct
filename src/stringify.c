#include <reduct/handle.h>
#include <reduct/item.h>
#include <reduct/list.h>
#include <reduct/number.h>
#include <reduct/stringify.h>

REDUCT_API size_t reduct_stringify(reduct_t* reduct, reduct_handle_t handle, char* buffer, size_t size)
{
    assert(reduct != NULL);
    assert(buffer != NULL || size == 0);

    if (REDUCT_HANDLE_IS_TRUE(handle))
    {
        return snprintf(buffer, size, "true");
    }

    if (REDUCT_HANDLE_IS_FALSE(handle))
    {
        return snprintf(buffer, size, "false");
    }

    if (REDUCT_HANDLE_IS_NONE(handle))
    {
        return snprintf(buffer, size, "none");
    }

    if (REDUCT_HANDLE_IS_UNSET(handle))
    {
        return snprintf(buffer, size, "<unset>");
    }

    if (!REDUCT_HANDLE_IS_ITEM(handle))
    {
        if (REDUCT_HANDLE_IS_NUMBER(handle))
        {
            return reduct_number_format(buffer, size, REDUCT_HANDLE_TO_NUMBER(handle));
        }

        return snprintf(buffer, size, "<unknown>");
    }

    reduct_item_t* item = REDUCT_HANDLE_TO_ITEM(handle);
    switch (item->type)
    {
    case REDUCT_ITEM_TYPE_STRING:
    {
        reduct_string_t* string = &item->string;
        if (!(string->flags & REDUCT_STRING_FLAG_QUOTED))
        {
            return snprintf(buffer, size, "%.*s", (int)string->length, string->chars);
        }

        return snprintf(buffer, size, "\"%.*s\"", (int)string->length, string->chars);
    }
    case REDUCT_ITEM_TYPE_NATIVE:
    {
        return snprintf(buffer, size, "<native: %s>", item->native.name != NULL ? item->native.name : "anonymous");
    }
    case REDUCT_ITEM_TYPE_LIST:
    {
        size_t written = 0;
        size_t res = snprintf(buffer, size, "(");
        written += res;

        for (size_t i = 0; i < item->list.length; i++)
        {
            res = reduct_stringify(reduct, item->list.handles[i], size > written ? buffer + written : NULL,
                size > written ? size - written : 0);
            written += res;

            if (i + 1 < item->list.length)
            {
                res = snprintf(size > written ? buffer + written : NULL, size > written ? size - written : 0, " ");
                written += res;
            }
        }

        res = snprintf(size > written ? buffer + written : NULL, size > written ? size - written : 0, ")");
        written += res;

        return written;
    }
    case REDUCT_ITEM_TYPE_FUNCTION:
        return snprintf(buffer, size, "<function: %p>", (void*)item);
    case REDUCT_ITEM_TYPE_CLOSURE:
        return snprintf(buffer, size, "<closure: %p>", (void*)item);
    default:
        return snprintf(buffer, size, "<unknown>");
    }
    return 0;
}

REDUCT_API char* reduct_stringify_alloc(reduct_t* reduct, reduct_handle_t handle)
{
    size_t len = reduct_stringify(reduct, handle, NULL, 0);
    char* buffer = (char*)malloc(len + 1);
    if (buffer == NULL)
    {
        REDUCT_ERROR_INTERNAL(reduct, "out of memory");
        return NULL;
    }

    reduct_stringify(reduct, handle, buffer, len + 1);
    return buffer;
}

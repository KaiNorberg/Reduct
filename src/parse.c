#include <reduct/char.h>
#include <reduct/core.h>
#include <reduct/error.h>
#include <reduct/gc.h>
#include <reduct/io.h>
#include <reduct/item.h>
#include <reduct/list.h>
#include <reduct/number.h>
#include <reduct/parse.h>
#include <reduct/string.h>

typedef struct
{
    reduct_t* reduct;
    const char* ptr;
    reduct_module_t* module;
} reduct_parse_ctx_t;

static inline reduct_site_t reduct_parse_site(reduct_parse_ctx_t* ctx, const char* ptr)
{
    return (reduct_site_t){.offset = (uint32_t)(ptr - ctx->module->buffer), .moduleId = ctx->module->id};
}

#define REDUCT_PARSE_ERROR(_ctx, _ptr, ...) \
    reduct_error_raise((_ctx)->reduct, reduct_parse_site((_ctx), (_ptr)), REDUCT_ERROR_TYPE_SYNTAX, __VA_ARGS__)

static reduct_handle_t reduct_parse_expression(reduct_parse_ctx_t* ctx);
static inline reduct_list_t* reduct_parse_list(reduct_parse_ctx_t* ctx, char expectedClose, size_t position);
static inline reduct_string_t* reduct_parse_quoted_string(reduct_parse_ctx_t* ctx);
static inline reduct_handle_t reduct_parse_unquoted_string(reduct_parse_ctx_t* ctx);
static inline reduct_handle_t reduct_parse_infix(reduct_parse_ctx_t* ctx, size_t position);

static void reduct_parse_whitespace(reduct_parse_ctx_t* ctx)
{
    assert(ctx != NULL);

    while (ctx->ptr < ctx->module->end)
    {
        if (REDUCT_CHAR_IS_WHITESPACE(*ctx->ptr))
        {
            ctx->ptr++;
        }
        else if (*ctx->ptr == '/' && ctx->ptr + 1 < ctx->module->end && *(ctx->ptr + 1) == '/')
        {
            while (ctx->ptr < ctx->module->end && *ctx->ptr != '\n')
            {
                ctx->ptr++;
            }
        }
        else if (*ctx->ptr == '/' && ctx->ptr + 1 < ctx->module->end && *(ctx->ptr + 1) == '*')
        {
            ctx->ptr += 2;
            while (ctx->ptr < ctx->module->end)
            {
                if (*ctx->ptr == '*' && ctx->ptr + 1 < ctx->module->end && *(ctx->ptr + 1) == '/')
                {
                    ctx->ptr += 2;
                    break;
                }
                ctx->ptr++;
            }
        }
        else
        {
            break;
        }
    }
}

static reduct_handle_t reduct_parse_dot_finalize(reduct_parse_ctx_t* ctx, reduct_handle_t target, reduct_list_t* path)
{
    if (REDUCT_HANDLE_IS_NIL(target))
    {
        reduct_item_t* pathItem = REDUCT_LIST_TO_ITEM(path);
        REDUCT_PARSE_ERROR(ctx, ctx->module->buffer + pathItem->site.offset, "dot notation: missing target");
    }

    reduct_list_t* wrapper = reduct_list_new(ctx->reduct, 3);
    reduct_item_t* wrapperItem = REDUCT_LIST_TO_ITEM(wrapper);
    reduct_item_t* pathItem = REDUCT_LIST_TO_ITEM(path);
    wrapperItem->site = pathItem->site;

    wrapper->handles[0] = REDUCT_HANDLE_CREATE_SYMBOL(ctx->reduct, "get-in");
    wrapper->handles[1] = target;
    wrapper->handles[2] = (path->length == 2) ? path->handles[1] : REDUCT_HANDLE_FROM_LIST(path);

    return REDUCT_HANDLE_FROM_LIST(wrapper);
}

static reduct_handle_t reduct_parse_dot_chain(reduct_parse_ctx_t* ctx, reduct_handle_t head)
{
    REDUCT_SCRATCH_GET(ctx->reduct, pathHandles, reduct_handle_t, 16);
    pathHandles[0] = REDUCT_HANDLE_CREATE_SYMBOL(ctx->reduct, "list");
    size_t pathCount = 1;

    reduct_handle_t target = REDUCT_HANDLE_NIL(ctx->reduct);

    bool isFirst = true;
    reduct_handle_t current = head;
    while (1)
    {
        if (!REDUCT_HANDLE_IS_STRING(current))
        {
            REDUCT_SCRATCH_GROW(ctx->reduct, pathHandles, reduct_handle_t, pathCount + 1);
            pathHandles[pathCount++] = current;
            break;
        }

        reduct_string_t* string = REDUCT_HANDLE_TO_STRING(current);
        const char* start = string->chars;
        const char* dot;

        while ((dot = memchr(start, '.', (size_t)(string->chars + string->length - start))) != NULL)
        {
            size_t len = (size_t)(dot - start);
            if (len > 0)
            {
                reduct_string_t* part = reduct_string_lookup(ctx->reduct, start, len,
                    isFirst ? REDUCT_STRING_LOOKUP_NONE : REDUCT_STRING_LOOKUP_QUOTED);
                if (isFirst)
                {
                    target = REDUCT_HANDLE_FROM_STRING(part);
                    isFirst = false;
                }
                else
                {
                    REDUCT_SCRATCH_GROW(ctx->reduct, pathHandles, reduct_handle_t, pathCount + 1);
                    pathHandles[pathCount++] = REDUCT_HANDLE_FROM_STRING(part);
                }
            }
            start = dot + 1;
        }

        size_t remaining = (size_t)(string->chars + string->length - start);
        if (remaining > 0)
        {
            reduct_string_t* part = reduct_string_lookup(ctx->reduct, start, remaining,
                isFirst ? REDUCT_STRING_LOOKUP_NONE : REDUCT_STRING_LOOKUP_QUOTED);
            if (isFirst)
            {
                target = REDUCT_HANDLE_FROM_STRING(part);
                isFirst = false;
            }
            else
            {
                REDUCT_SCRATCH_GROW(ctx->reduct, pathHandles, reduct_handle_t, pathCount + 1);
                pathHandles[pathCount++] = REDUCT_HANDLE_FROM_STRING(part);
            }
        }

        if (string->length > 0 && string->chars[string->length - 1] == '.')
        {
            reduct_parse_whitespace(ctx);
            if (ctx->ptr >= ctx->module->end)
            {
                break;
            }
            current = reduct_parse_expression(ctx);
            continue;
        }
        break;
    }

    reduct_list_t* path = reduct_list_new_handles(ctx->reduct, pathCount, pathHandles);
    REDUCT_SCRATCH_PUT(ctx->reduct, pathHandles);

    return reduct_parse_dot_finalize(ctx, target, path);
}

static reduct_handle_t reduct_parse_expression(reduct_parse_ctx_t* ctx)
{
    size_t pos = (size_t)(ctx->ptr - ctx->module->buffer);
    reduct_handle_t result;

    switch (*ctx->ptr)
    {
    case '(':
        ctx->ptr++;
        return REDUCT_HANDLE_FROM_LIST(reduct_parse_list(ctx, ')', pos));
    case '{':
        ctx->ptr++;
        return reduct_parse_infix(ctx, pos);
    case '"':
        ctx->ptr++;
        return REDUCT_HANDLE_FROM_STRING(reduct_parse_quoted_string(ctx));
    default:
        result = reduct_parse_unquoted_string(ctx);
        break;
    }

    if (REDUCT_HANDLE_IS_STRING(result))
    {
        reduct_string_t* string = REDUCT_HANDLE_TO_STRING(result);
        if (memchr(string->chars, '.', string->length))
        {
            return reduct_parse_dot_chain(ctx, result);
        }
    }

    return result;
}

typedef enum
{
    REDUCT_PARSE_PRECEDENCE_NONE = 0,
    REDUCT_PARSE_PRECEDENCE_LOGICAL_OR,
    REDUCT_PARSE_PRECEDENCE_LOGICAL_AND,
    REDUCT_PARSE_PRECEDENCE_COMPARISON,
    REDUCT_PARSE_PRECEDENCE_BITWISE,
    REDUCT_PARSE_PRECEDENCE_SHIFT,
    REDUCT_PARSE_PRECEDENCE_ADD_SUB,
    REDUCT_PARSE_PRECEDENCE_MUL_DIV,
    REDUCT_PARSE_PRECEDENCE_UNARY,
    REDUCT_PARSE_PRECEDENCE_MAX,
} reduct_parse_precedence_t;

static bool reduct_parse_compare_suffix(reduct_string_t* string, const char* suffix)
{
    size_t suffixLen = strlen(suffix);
    if (string->length < suffixLen)
    {
        return false;
    }
    return memcmp(string->chars + string->length - suffixLen, suffix, suffixLen) == 0;
}

static reduct_string_t* reduct_parse_get_operator_string(reduct_parse_ctx_t* ctx, reduct_handle_t handle, bool unary)
{
    if (!REDUCT_HANDLE_IS_ITEM(handle))
    {
        return NULL;
    }
    reduct_item_t* item = REDUCT_HANDLE_TO_ITEM(handle);

    if (item->type == REDUCT_ITEM_TYPE_STRING)
    {
        return &item->string;
    }
    else if (!unary && item->type == REDUCT_ITEM_TYPE_LIST && item->length >= 3)
    {
        reduct_list_t* list = &item->list;
        reduct_handle_t head = list->handles[0];
        if (REDUCT_HANDLE_IS_STRING(head) && reduct_string_is_equal(REDUCT_HANDLE_TO_STRING(head), "get-in", 6))
        {
            reduct_handle_t last = list->handles[list->length - 1];
            if (REDUCT_HANDLE_IS_STRING(last))
            {
                return REDUCT_HANDLE_TO_STRING(last);
            }
        }
    }
    return NULL;
}

static reduct_parse_precedence_t reduct_parse_get_precedence(reduct_parse_ctx_t* ctx, reduct_handle_t handle,
    bool unary)
{
    reduct_string_t* string = reduct_parse_get_operator_string(ctx, handle, unary);

    if (string == NULL)
    {
        return REDUCT_PARSE_PRECEDENCE_NONE;
    }

    if (string->length == 0)
    {
        return REDUCT_PARSE_PRECEDENCE_NONE;
    }

    char last = string->chars[string->length - 1];

    if (unary)
    {
        if ((last == 't' && reduct_parse_compare_suffix(string, "not")) ||
            (last == '-' && reduct_parse_compare_suffix(string, "-")))
        {
            return REDUCT_PARSE_PRECEDENCE_UNARY;
        }
        return REDUCT_PARSE_PRECEDENCE_NONE;
    }

    switch (last)
    {
    case 'r':
        if (reduct_parse_compare_suffix(string, "or"))
        {
            return REDUCT_PARSE_PRECEDENCE_LOGICAL_OR;
        }
        break;
    case 'd':
        if (reduct_parse_compare_suffix(string, "and"))
        {
            return REDUCT_PARSE_PRECEDENCE_LOGICAL_AND;
        }
        break;
    case '<':
        if (reduct_parse_compare_suffix(string, "<<"))
        {
            return REDUCT_PARSE_PRECEDENCE_SHIFT;
        }
        if (reduct_parse_compare_suffix(string, "<"))
        {
            return REDUCT_PARSE_PRECEDENCE_COMPARISON;
        }
        break;
    case '>':
        if (reduct_parse_compare_suffix(string, ">>"))
        {
            return REDUCT_PARSE_PRECEDENCE_SHIFT;
        }
        if (reduct_parse_compare_suffix(string, ">"))
        {
            return REDUCT_PARSE_PRECEDENCE_COMPARISON;
        }
        break;
    case '=':
        if (reduct_parse_compare_suffix(string, "==") || reduct_parse_compare_suffix(string, "!=") ||
            reduct_parse_compare_suffix(string, "<=") || reduct_parse_compare_suffix(string, ">="))
        {
            return REDUCT_PARSE_PRECEDENCE_COMPARISON;
        }
        break;
    case '&':
    case '|':
    case '^':
        if (reduct_parse_compare_suffix(string, "&") || reduct_parse_compare_suffix(string, "|") ||
            reduct_parse_compare_suffix(string, "^"))
        {
            return REDUCT_PARSE_PRECEDENCE_BITWISE;
        }
        break;
    case '*':
    case '/':
    case '%':
        if (reduct_parse_compare_suffix(string, "*") || reduct_parse_compare_suffix(string, "/") ||
            reduct_parse_compare_suffix(string, "%"))
        {
            return REDUCT_PARSE_PRECEDENCE_MUL_DIV;
        }
        break;
    case '+':
    case '-':
        if (reduct_parse_compare_suffix(string, "+") || reduct_parse_compare_suffix(string, "-"))
        {
            return REDUCT_PARSE_PRECEDENCE_ADD_SUB;
        }
        break;
    }

    const char* ptr = ctx->module->buffer + REDUCT_STRING_TO_ITEM(string)->site.offset;
    REDUCT_PARSE_ERROR(ctx, ptr, "unexpected operator '%.*s'", (int)string->length, string->chars);
}

static reduct_handle_t reduct_parse_infix_transform_recursive(reduct_parse_ctx_t* ctx, reduct_list_t* list, size_t* pos,
    reduct_parse_precedence_t minPrecedence)
{
    if (*pos >= list->length)
    {
        return REDUCT_HANDLE_NIL(ctx->reduct);
    }

    reduct_handle_t first = list->handles[*pos];
    reduct_handle_t left;
    reduct_parse_precedence_t unaryPrecedence = reduct_parse_get_precedence(ctx, first, true);

    if (unaryPrecedence > REDUCT_PARSE_PRECEDENCE_NONE)
    {
        (*pos)++;
        reduct_handle_t operand = reduct_parse_infix_transform_recursive(ctx, list, pos, unaryPrecedence);
        reduct_list_t* call = reduct_list_new(ctx->reduct, 2);
        call->handles[0] = first;
        call->handles[1] = operand;
        left = REDUCT_HANDLE_FROM_ITEM(REDUCT_LIST_TO_ITEM(call));
    }
    else
    {
        left = first;
        (*pos)++;
    }

    while (*pos < list->length)
    {
        reduct_handle_t op = list->handles[*pos];
        reduct_parse_precedence_t prec = reduct_parse_get_precedence(ctx, op, false);
        if (prec == REDUCT_PARSE_PRECEDENCE_NONE || prec < minPrecedence)
        {
            break;
        }

        (*pos)++;
        if (*pos >= list->length)
        {
            reduct_string_t* opString = reduct_parse_get_operator_string(ctx, op, false);
            reduct_item_t* opItem = REDUCT_HANDLE_TO_ITEM(op);
            REDUCT_PARSE_ERROR(ctx, ctx->module->buffer + opItem->site.offset,
                "infix operator '%.*s' missing right operand", (int)opString->length, opString->chars);
        }

        reduct_handle_t right = reduct_parse_infix_transform_recursive(ctx, list, pos, prec + 1);

        reduct_list_t* call = reduct_list_new(ctx->reduct, 3);
        call->handles[0] = op;
        call->handles[1] = left;
        call->handles[2] = right;
        left = REDUCT_HANDLE_FROM_ITEM(REDUCT_LIST_TO_ITEM(call));
    }

    return left;
}

static inline reduct_handle_t reduct_parse_infix(reduct_parse_ctx_t* ctx, size_t position)
{
    reduct_list_t* list = reduct_parse_list(ctx, '}', position);

    if (list->length == 0)
    {
        return REDUCT_HANDLE_FROM_LIST(reduct_list_new(ctx->reduct, 0));
    }

    size_t pos = 0;
    reduct_handle_t result = reduct_parse_infix_transform_recursive(ctx, list, &pos, REDUCT_PARSE_PRECEDENCE_NONE);

    if (pos < list->length)
    {
        reduct_string_t* string = reduct_parse_get_operator_string(ctx, list->handles[pos], false);
        const char* ptr = ctx->module->buffer + position;

        if (string != NULL)
        {
            REDUCT_PARSE_ERROR(ctx, ptr, "missing operator before '%.*s'", (int)string->length, string->chars);
        }
        REDUCT_PARSE_ERROR(ctx, ptr, "missing operator in infix block");
    }

    return result;
}

static inline void reduct_parse_validate_escapes(reduct_parse_ctx_t* ctx, const char* start, size_t len)
{
    assert(ctx != NULL);
    assert(start != NULL);

    for (size_t i = 0; i < len; i++)
    {
        if (start[i] != '\\')
        {
            continue;
        }

        if (i + 1 >= len)
        {
            REDUCT_PARSE_ERROR(ctx, start + i, "unexpected '\\' at the end of a quoted string");
        }

        char escaped = start[++i];
        if (reductCharTable[(unsigned char)escaped].decodeEscape != 0)
        {
            continue;
        }

        if (escaped == 'x')
        {
            if (i + 2 >= len || !REDUCT_CHAR_IS_HEX_DIGIT(start[i + 1]) || !REDUCT_CHAR_IS_HEX_DIGIT(start[i + 2]))
            {
                REDUCT_PARSE_ERROR(ctx, start + i - 1, "invalid hexadecimal escape sequence, expected two hex digits");
            }

            i += 2;
            continue;
        }

        REDUCT_PARSE_ERROR(ctx, start + i - 1, "unknown escape sequence '\\%c'", escaped);
    }
}

static inline reduct_string_t* reduct_parse_quoted_string(reduct_parse_ctx_t* ctx)
{
    assert(ctx != NULL);

    const char* start = ctx->ptr;
    while (ctx->ptr < ctx->module->end)
    {
        if (*ctx->ptr == '\\' && ctx->ptr + 1 < ctx->module->end)
        {
            ctx->ptr += 2;
        }
        else if (*ctx->ptr == '"')
        {
            break;
        }
        else
        {
            ctx->ptr++;
        }
    }

    if (ctx->ptr >= ctx->module->end)
    {
        REDUCT_PARSE_ERROR(ctx, start, "unexpected end of file, missing '\"'");
    }

    size_t len = (size_t)(ctx->ptr - start);
    reduct_parse_validate_escapes(ctx, start, len);

    reduct_string_t* string = reduct_string_lookup(ctx->reduct, start, len, REDUCT_STRING_LOOKUP_QUOTED);

    reduct_item_t* item = REDUCT_STRING_TO_ITEM(string);
    item->site = (reduct_site_t){.offset = (uint32_t)(start - ctx->module->buffer), .moduleId = ctx->module->id};

    if (*ctx->ptr == '"')
    {
        ctx->ptr++;
    }

    return string;
}

static inline reduct_handle_t reduct_parse_unquoted_string(reduct_parse_ctx_t* ctx)
{
    assert(ctx != NULL);

    const char* start = ctx->ptr;
    while (ctx->ptr < ctx->module->end && !REDUCT_CHAR_IS_WHITESPACE(*ctx->ptr) && *ctx->ptr != '(' &&
        *ctx->ptr != ')' && *ctx->ptr != '{' && *ctx->ptr != '}')
    {
        ctx->ptr++;
    }
    size_t len = (size_t)(ctx->ptr - start);

    if (len == 0)
    {
        REDUCT_PARSE_ERROR(ctx, ctx->ptr, "unexpected character '%c'", *ctx->ptr);
    }

    double value = 0.0;
    if (reduct_number_parse(start, len, &value))
    {
        return REDUCT_HANDLE_FROM_NUMBER(value);
    }

    reduct_string_t* string = reduct_string_lookup(ctx->reduct, start, len, REDUCT_STRING_LOOKUP_NONE);

    reduct_item_t* item = REDUCT_STRING_TO_ITEM(string);
    item->site = (reduct_site_t){.offset = (uint32_t)(start - ctx->module->buffer), .moduleId = ctx->module->id};

    return REDUCT_HANDLE_FROM_STRING(string);
}

static inline reduct_list_t* reduct_parse_list(reduct_parse_ctx_t* ctx, char expectedClose, size_t position)
{
    REDUCT_SCRATCH_GET(ctx->reduct, handles, reduct_handle_t, 16);
    size_t count = 0;

    if (ctx->ptr >= ctx->module->end)
    {
        REDUCT_PARSE_ERROR(ctx, ctx->ptr, "unexpected end of file");
    }

    while (1)
    {
        reduct_parse_whitespace(ctx);
        if (ctx->ptr >= ctx->module->end)
        {
            if (expectedClose == '\0')
            {
                break;
            }

            REDUCT_PARSE_ERROR(ctx, ctx->ptr, "unexpected end of file, missing '%c'", expectedClose);
        }

        if (*ctx->ptr == expectedClose)
        {
            ctx->ptr++;
            break;
        }

        REDUCT_SCRATCH_GROW(ctx->reduct, handles, reduct_handle_t, count + 1);
        handles[count++] = reduct_parse_expression(ctx);
    }

    reduct_list_t* list = reduct_list_new_handles(ctx->reduct, count, handles);
    reduct_item_t* listItem = REDUCT_LIST_TO_ITEM(list);
    listItem->site = (reduct_site_t){.offset = (uint32_t)position, .moduleId = ctx->module->id};

    REDUCT_SCRATCH_PUT(ctx->reduct, handles);
    return list;
}

static inline reduct_handle_t reduct_parse_input(reduct_t* reduct, reduct_module_t* module)
{
    assert(reduct != NULL);
    assert(module != NULL);

    reduct_parse_ctx_t ctx;
    ctx.reduct = reduct;
    ctx.module = module;
    ctx.ptr = module->buffer;

    if (ctx.ptr + 1 < ctx.module->end && *ctx.ptr == '#' && *(ctx.ptr + 1) == '!')
    {
        while (ctx.ptr < ctx.module->end && *ctx.ptr != '\n')
        {
            ctx.ptr++;
        }
    }

    reduct_list_t* list = reduct_parse_list(&ctx, '\0', 0);

    if (list->length == 0)
    {
        return REDUCT_HANDLE_NIL(reduct);
    }

    reduct_list_t* wrapper = reduct_list_new(reduct, list->length + 1);
    reduct_item_t* wrapperItem = REDUCT_LIST_TO_ITEM(wrapper);
    wrapperItem->site = (reduct_site_t){.offset = 0, .moduleId = module->id};

    wrapper->handles[0] = REDUCT_HANDLE_CREATE_SYMBOL(reduct, "do");
    memcpy(wrapper->handles + 1, list->handles, list->length * sizeof(reduct_handle_t));

    return REDUCT_HANDLE_FROM_LIST(wrapper);
}

REDUCT_API reduct_handle_t reduct_parse(reduct_t* reduct, const char* str, size_t len, const char* path)
{
    assert(reduct != NULL);
    assert(str != NULL);

    if (reduct == NULL || str == NULL)
    {
        REDUCT_ERROR_INTERNAL(reduct, "invalid arguments");
    }

    reduct_module_t* module = reduct_module_new(reduct, str, len, path, REDUCT_MODULE_FLAG_NONE);
    if (module == NULL)
    {
        REDUCT_ERROR_INTERNAL(reduct, "out of memory");
    }

    return reduct_parse_input(reduct, module);
}

REDUCT_API reduct_handle_t reduct_parse_file(reduct_t* reduct, const char* path)
{
    assert(reduct != NULL);
    assert(path != NULL);

    const size_t pathLength = strlen(path);

    reduct_io_metadata_t metadata;
    if (!reduct_io_metadata(reduct, path, pathLength, &metadata))
    {
        REDUCT_ERROR_INTERNAL(reduct, "could not open file '%s'", path);
    }

    if (metadata.size > REDUCT_IO_MAX_SIZE)
    {
        REDUCT_ERROR_INTERNAL(reduct, "the file '%s' is too large to parse", path);
    }

    const reduct_io_descriptor_t stream = reduct_io_open(reduct, path, pathLength, REDUCT_IO_MODE_READ);

    size_t length = 0;
    char* buffer = NULL;

    reduct_error_t error = REDUCT_ERROR();
    REDUCT_ERROR_TRY(reduct, &error)
    {
        buffer = reduct_io_read_all(reduct, stream, (size_t)metadata.size, REDUCT_IO_MAX_SIZE, &length);
        reduct_io_close(reduct, stream);
    }

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        free(buffer);
        reduct_error_push(reduct, &error);
    }

    reduct_module_t* module = reduct_module_new(reduct, buffer, length, path, REDUCT_MODULE_FLAG_BUFFER_OWNED);
    if (module == NULL)
    {
        free(buffer);
        REDUCT_ERROR_INTERNAL(reduct, "out of memory");
    }

    return reduct_parse_input(reduct, module);
}

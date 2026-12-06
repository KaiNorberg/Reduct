#include <reduct/closure.h>
#include <reduct/error.h>
#include <reduct/eval.h>
#include <reduct/function.h>
#include <reduct/item.h>
#include <reduct/module.h>
#include <reduct/reduct.h>
#include <reduct/site.h>

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline const char* reduct_error_type_str(reduct_error_type_t type)
{
    switch (type)
    {
    case REDUCT_ERROR_TYPE_SYNTAX:
        return "syntax error";
    case REDUCT_ERROR_TYPE_COMPILE:
        return "compile error";
    case REDUCT_ERROR_TYPE_RUNTIME:
        return "runtime error";
    case REDUCT_ERROR_TYPE_INTERNAL:
        return "internal error";
    default:
        return "error";
    }
}

static inline void reduct_error_print_source_line(FILE* file, const char* input, size_t inputLength, size_t row,
    size_t column, size_t regionLength, size_t index)
{
    const char* lineStart = input + index;
    while (lineStart > input && *(lineStart - 1) != '\n')
    {
        lineStart--;
    }

    const char* lineEnd = input + index;
    while (lineEnd < input + inputLength && *lineEnd != '\n' && *lineEnd != '\r')
    {
        lineEnd++;
    }

    size_t lineLen = (size_t)(lineEnd - lineStart);

    fprintf(file, " %4zu | %.*s\n", row, (int)lineLen, lineStart);
    fprintf(file, "      | ");

    for (size_t i = 0; i < column - 1; i++)
    {
        fwrite(" ", 1, 1, file);
    }
    size_t indicatorLen = regionLength > 0 ? regionLength : 1;
    size_t maxIndicatorLen = lineLen > (column - 1) ? lineLen - (column - 1) : 1;
    if (indicatorLen > maxIndicatorLen)
    {
        indicatorLen = maxIndicatorLen;
    }
    for (size_t i = 0; i < indicatorLen; i++)
    {
        fwrite("^", 1, 1, file);
    }
    fwrite("\n", 1, 1, file);
}

static inline void reduct_error_print_context(FILE* file, const char* input, size_t inputLength, size_t row,
    size_t column, size_t regionLength, size_t index)
{
    if (row > 1)
    {
        const char* lineStartCurr = input + index;
        while (lineStartCurr > input && *(lineStartCurr - 1) != '\n')
        {
            lineStartCurr--;
        }
        if (lineStartCurr > input)
        {
            const char* lineStartPrev = lineStartCurr - 1;
            while (lineStartPrev > input && *(lineStartPrev - 1) != '\n')
            {
                lineStartPrev--;
            }
            const char* lineEndPrev = lineStartCurr - 1;
            while (lineEndPrev < input + inputLength && *lineEndPrev != '\n' && *lineEndPrev != '\r')
            {
                lineEndPrev++;
            }
            fprintf(file, " %4zu | %.*s\n", row - 1, (int)(lineEndPrev - lineStartPrev), lineStartPrev);
        }
    }

    reduct_error_print_source_line(file, input, inputLength, row, column, regionLength, index);

    const char* lineEndCurr = input + index;
    while (lineEndCurr < input + inputLength && *lineEndCurr != '\n' && *lineEndCurr != '\r')
    {
        lineEndCurr++;
    }

    if (lineEndCurr < input + inputLength && (*lineEndCurr == '\n' || *lineEndCurr == '\r'))
    {
        const char* nextLine = lineEndCurr + 1;
        if (nextLine < input + inputLength)
        {
            const char* nextEnd = nextLine;
            while (nextEnd < input + inputLength && *nextEnd != '\n' && *nextEnd != '\r')
            {
                nextEnd++;
            }
            fprintf(file, " %4zu | %.*s\n", row + 1, (int)(nextEnd - nextLine), nextLine);
        }
    }
}

static inline reduct_module_t* reduct_error_get_module(const reduct_error_t* error, reduct_site_t site)
{
    if (error->reduct == NULL || reduct_site_is_none(site))
    {
        return NULL;
    }

    return reduct_module_lookup(error->reduct, site.moduleId);
}

static inline const char* reduct_error_get_path(const reduct_error_t* error, reduct_site_t site)
{
    reduct_module_t* module = reduct_error_get_module(error, site);
    if (module == NULL)
    {
        return NULL;
    }

    return module->path[0] != '\0' ? module->path : "<eval>";
}

REDUCT_API void reduct_error_print(const reduct_error_t* error, FILE* file)
{
    assert(error != NULL);

    size_t row = 1;
    size_t column = 1;
    if (error->reduct != NULL)
    {
        reduct_site_get_row_column(error->reduct, error->site, &row, &column);
    }

    const char* typeStr = reduct_error_type_str(error->type);
    const char* path = reduct_error_get_path(error, error->site);
    reduct_module_t* module = reduct_error_get_module(error, error->site);

    if (path != NULL)
    {
        fprintf(file, "%s:%zu:%zu: %s: %s\n", path, row, column, typeStr, error->message);
    }
    else
    {
        fprintf(file, "%s: %s\n", typeStr, error->message);
    }

    if (module != NULL)
    {
        size_t inputLength = (size_t)(module->end - module->buffer);
        size_t index = error->site.offset < inputLength ? error->site.offset : inputLength;
        size_t regionLength = reduct_site_get_length(error->reduct, error->site);
        if (regionLength == 0)
        {
            regionLength = 1;
        }

        reduct_error_print_context(file, module->buffer, inputLength, row, column, regionLength, index);
    }
    else
    {
        fwrite("\n", 1, 1, file);
    }

    if (error->type == REDUCT_ERROR_TYPE_RUNTIME && error->frameCount > 0)
    {
        fprintf(file, "\nStack trace:\n");
        for (uint8_t i = 0; i < error->frameCount; i++)
        {
            reduct_site_t site = error->frames[i];
            const char* framePath = reduct_error_get_path(error, site);
            if (framePath == NULL)
            {
                fprintf(file, "  at <native>\n");
                continue;
            }

            size_t frameRow = 1;
            size_t frameColumn = 1;
            reduct_site_get_row_column(error->reduct, site, &frameRow, &frameColumn);
            fprintf(file, "  at %s:%zu:%zu\n", framePath, frameRow, frameColumn);
        }
    }
}

static inline void reduct_error_vformat(reduct_error_t* error, reduct_site_t site, reduct_error_type_t type,
    const char* message, va_list args)
{
    assert(error != NULL);
    assert(message != NULL);

    error->site = site;
    error->type = type;
    error->frameCount = 0;

    vsnprintf(error->message, REDUCT_ERROR_MAX_LEN, message, args);

    size_t wrote = strlen(error->message);
    if (wrote == REDUCT_ERROR_MAX_LEN - 1 && REDUCT_ERROR_MAX_LEN >= 4)
    {
        error->message[REDUCT_ERROR_MAX_LEN - 4] = '.';
        error->message[REDUCT_ERROR_MAX_LEN - 3] = '.';
        error->message[REDUCT_ERROR_MAX_LEN - 2] = '.';
        error->message[REDUCT_ERROR_MAX_LEN - 1] = '\0';
    }
}

REDUCT_API void reduct_error_push(reduct_t* reduct, reduct_error_t* error)
{
    assert(reduct != NULL);
    assert(error != NULL);

    error->type = REDUCT_ERROR_TYPE_NONE;
    error->reduct = reduct;
    error->evalFrameCount = reduct->eval.frameCount;
    error->evalRegCount = reduct->eval.regCount;
    error->scratchSize = reduct->scratch.size;
    error->prev = reduct->error;
    reduct->error = error;
}

REDUCT_API void reduct_error_pop(reduct_t* reduct)
{
    assert(reduct != NULL);
    assert(reduct->error != NULL);

    if (!REDUCT_ERROR_SUCCESS(reduct->error))
    {
        reduct->eval.frameCount = reduct->error->evalFrameCount;
        reduct->eval.regCount = reduct->error->evalRegCount;
        reduct->scratch.size = reduct->error->scratchSize;
    }

    reduct->error = reduct->error->prev;
}

REDUCT_API REDUCT_NORETURN void reduct_error_raise(reduct_t* reduct, reduct_site_t site, reduct_error_type_t type,
    const char* message, ...)
{
    assert(reduct != NULL);
    assert(reduct->error != NULL);
    assert(message != NULL);

    if (reduct_site_is_none(site) && reduct->eval.frameCount > 0)
    {
        site = reduct_site_from_frame(reduct, reduct->eval.frameCount - 1);
    }

    reduct_error_t* error = reduct->error;
    va_list args;
    va_start(args, message);
    reduct_error_vformat(error, site, type, message, args);
    va_end(args);

    if (type == REDUCT_ERROR_TYPE_RUNTIME)
    {
        for (size_t i = reduct->eval.frameCount; i > 1 && error->frameCount < REDUCT_ERROR_BACKTRACE_MAX; i--)
        {
            error->frames[error->frameCount++] = reduct_site_from_frame(reduct, i - 2);
        }
    }

    longjmp(error->jmp, true);
}

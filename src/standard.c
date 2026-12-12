#include "reduct/list.h"
#include <reduct/build.h>
#include <reduct/char.h>
#include <reduct/core.h>
#include <reduct/defs.h>
#include <reduct/emit.h>
#include <reduct/error.h>
#include <reduct/eval.h>
#include <reduct/gc.h>
#include <reduct/handle.h>
#include <reduct/io.h>
#include <reduct/item.h>
#include <reduct/native.h>
#include <reduct/number.h>
#include <reduct/parse.h>
#include <reduct/standard.h>
#include <reduct/string.h>
#include <reduct/stringify.h>
#include <reduct/task.h>

#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "standard_internal.h"

#define REDUCT_STANDARD_ASSERT_ARGC_EQ(_reduct, _argc, _count, _name) \
    REDUCT_ERROR_ASSERT(_reduct, (_argc) == (_count), _name ": expected " #_count " argument(s), got %zu", \
        (size_t)(_argc))

#define REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(_reduct, _argc, _count, _name) \
    REDUCT_ERROR_ASSERT(_reduct, (_argc) >= (_count), _name ": expected at least " #_count " argument(s), got %zu", \
        (size_t)(_argc))

#define REDUCT_STANDARD_ASSERT_ARGC_RANGE(_reduct, _argc, _min, _max, _name) \
    REDUCT_ERROR_ASSERT(_reduct, (_argc) >= (_min) && (_argc) <= (_max), \
        _name ": expected " #_min " to " #_max " argument(s), got %zu", (size_t)(_argc))

static reduct_handle_t reduct_standard_assert(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "assert!");

    reduct_handle_t state = argv[0];
    reduct_handle_t cond = argv[1];

    reduct_handle_t msg = argv[2];

    if (!REDUCT_HANDLE_IS_TRUTHY(cond))
    {
        const char* str;
        size_t len;
        reduct_handle_string_data(reduct, msg, &str, &len);
        REDUCT_ERROR_THROW(reduct, "%.*s", (int)len, str);
    }

    return state;
}

static reduct_handle_t reduct_standard_throw(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "throw!");

    reduct_handle_t msg = argv[0];

    const char* str;
    size_t len;
    reduct_handle_string_data(reduct, msg, &str, &len);
    REDUCT_ERROR_THROW(reduct, "%.*s", (int)len, str);

    return REDUCT_HANDLE_NONE();
}

static reduct_handle_t reduct_standard_try(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "try");

    reduct_handle_t callable = argv[0];

    reduct_handle_t catchFn = argv[1];

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_CALLABLE(callable), "try: expected callable, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(callable));
    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_CALLABLE(catchFn), "try: expected callable, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(catchFn));

    reduct_error_t error = REDUCT_ERROR();
    reduct_handle_t result = REDUCT_HANDLE_NONE();

    REDUCT_ERROR_TRY(reduct, &error)
    {
        result = reduct_eval_call(reduct, callable, 0, NULL);
    }

    if (REDUCT_ERROR_SUCCESS(&error))
    {
        return result;
    }

    reduct_handle_t msg =
        REDUCT_HANDLE_FROM_STRING(reduct_string_new_buffer_quoted(reduct, error.message, strlen(error.message)));
    return reduct_eval_call(reduct, catchFn, 1, &msg);
}

#define REDUCT_STANDARD_PARALLEL_MIN 128
#define REDUCT_STANDARD_CHUNKS_PER_THREAD 4
#define REDUCT_STANDARD_CHUNK_MIN 16

typedef struct
{
    reduct_task_id_t id;
    reduct_list_t* source;
    reduct_handle_t callable;
    reduct_handle_t* results;
    size_t start;
    size_t end;
    size_t count;
    size_t match;
    reduct_error_t* error;
    _Atomic(bool)* failed;
} reduct_standard_task_t;

static void reduct_standard_task_fail(reduct_standard_task_t* task, reduct_error_t* error)
{
    if (REDUCT_ERROR_SUCCESS(error))
    {
        return;
    }

    bool expected = false;
    if (atomic_compare_exchange_strong_explicit(task->failed, &expected, true, memory_order_acq_rel,
            memory_order_acquire))
    {
        *task->error = *error;
    }
}

static size_t reduct_standard_chunk_size(reduct_t* reduct, size_t length)
{
    size_t chunks = (size_t)reduct->global->threadCount * REDUCT_STANDARD_CHUNKS_PER_THREAD;
    chunks = REDUCT_MIN(chunks, REDUCT_TASK_QUEUE_MAX);

    size_t chunkSize = (length + chunks - 1) / chunks;

    return REDUCT_MAX(chunkSize, REDUCT_STANDARD_CHUNK_MIN);
}

static void reduct_standard_task_init(reduct_standard_task_t* task, reduct_list_t* source, reduct_handle_t callable,
    reduct_handle_t* results, size_t start, size_t end, reduct_error_t* error, _Atomic(bool)* failed)
{
    task->source = source;
    task->callable = callable;
    task->results = results;
    task->start = start;
    task->end = end;
    task->count = 0;
    task->match = SIZE_MAX;
    task->error = error;
    task->failed = failed;
}

static void reduct_standard_task_dispatch(reduct_t* reduct, reduct_standard_task_t* task,
    void (*func)(reduct_t* reduct, void* arg))
{
    if (!reduct_task_create(reduct, func, task, &task->id))
    {
        task->id = REDUCT_TASK_ID_INVALID;
        func(reduct, task);
    }
}

static void reduct_standard_map_worker(reduct_t* reduct, void* arg)
{
    reduct_standard_task_t* task = (reduct_standard_task_t*)arg;
    reduct_error_t error = REDUCT_ERROR();

    REDUCT_ERROR_TRY(reduct, &error)
    {
        for (size_t i = task->start; i < task->end; i++)
        {
            reduct_handle_t item = task->source->handles[i];
            reduct_handle_t result = reduct_eval_call(reduct, task->callable, 1, &item);

            REDUCT_HANDLE_RETAIN(reduct, result);
            task->results[i] = result;
            task->count++;
        }
    }

    reduct_standard_task_fail(task, &error);
}

static void reduct_standard_filter_worker(reduct_t* reduct, void* arg)
{
    reduct_standard_task_t* task = (reduct_standard_task_t*)arg;
    reduct_error_t error = REDUCT_ERROR();

    REDUCT_ERROR_TRY(reduct, &error)
    {
        for (size_t i = task->start; i < task->end; i++)
        {
            reduct_handle_t item = task->source->handles[i];
            if (REDUCT_HANDLE_IS_TRUTHY(reduct_eval_call(reduct, task->callable, 1, &item)))
            {
                task->results[task->start + task->count] = item;
                task->count++;
            }
        }
    }

    reduct_standard_task_fail(task, &error);
}

static void reduct_standard_find_worker(reduct_t* reduct, void* arg)
{
    reduct_standard_task_t* task = (reduct_standard_task_t*)arg;
    reduct_error_t error = REDUCT_ERROR();

    REDUCT_ERROR_TRY(reduct, &error)
    {
        for (size_t i = task->start; i < task->end; i++)
        {
            reduct_handle_t item = task->source->handles[i];
            if (REDUCT_HANDLE_IS_TRUTHY(reduct_eval_call(reduct, task->callable, 1, &item)))
            {
                task->match = i;
                break;
            }
        }
    }

    reduct_standard_task_fail(task, &error);
}

static reduct_handle_t reduct_standard_map(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "map");

    reduct_handle_t list = argv[0];
    reduct_handle_t callable = argv[1];

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(list), "map: expected list, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(list));
    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_CALLABLE(callable), "map: expected callable, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(callable));

    reduct_list_t* sourceList = REDUCT_HANDLE_TO_LIST(list);

    if (sourceList->length < REDUCT_STANDARD_PARALLEL_MIN)
    {
        reduct_list_t* mapped = reduct_list_new(reduct, sourceList->length);
        reduct_list_retain(reduct, mapped);

        for (size_t i = 0; i < sourceList->length; i++)
        {
            mapped->handles[i] = reduct_eval_call(reduct, callable, 1, &sourceList->handles[i]);
        }

        reduct_list_release(reduct, mapped);
        return REDUCT_HANDLE_FROM_LIST(mapped);
    }

    size_t chunkSize = reduct_standard_chunk_size(reduct, sourceList->length);
    size_t chunkCount = (sourceList->length + chunkSize - 1) / chunkSize;

    reduct_error_t error = REDUCT_ERROR();
    _Atomic(bool) failed = false;

    REDUCT_SCRATCH_GET(reduct, tasks, reduct_standard_task_t, chunkCount);
    REDUCT_SCRATCH_GET(reduct, results, reduct_handle_t, sourceList->length);

    reduct_handle_t mapped = REDUCT_HANDLE_CREATE_LIST(reduct, sourceList->length);
    reduct_list_t* mappedList = REDUCT_HANDLE_TO_LIST(mapped);
    REDUCT_HANDLE_RETAIN(reduct, mapped);

    for (size_t i = 0; i < chunkCount; i++)
    {
        size_t start = i * chunkSize;
        size_t end = REDUCT_MIN(start + chunkSize, sourceList->length);

        reduct_standard_task_init(&tasks[i], sourceList, callable, results, start, end, &error, &failed);
        reduct_standard_task_dispatch(reduct, &tasks[i], reduct_standard_map_worker);
    }

    for (size_t i = 0; i < chunkCount; i++)
    {
        reduct_task_join(reduct, tasks[i].id);
    }

    if (REDUCT_ERROR_SUCCESS(&error))
    {
        for (size_t i = 0; i < sourceList->length; i++)
        {
            mappedList->handles[i] = results[i];
            REDUCT_HANDLE_RELEASE(reduct, results[i]);
        }
    }
    else
    {
        for (size_t i = 0; i < chunkCount; i++)
        {
            for (size_t j = 0; j < tasks[i].count; j++)
            {
                REDUCT_HANDLE_RELEASE(reduct, results[tasks[i].start + j]);
            }
        }
    }

    REDUCT_SCRATCH_PUT(reduct, results);
    REDUCT_SCRATCH_PUT(reduct, tasks);
    REDUCT_HANDLE_RELEASE(reduct, mapped);

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        REDUCT_ERROR_RETHROW(reduct, &error);
    }

    return mapped;
}

static reduct_handle_t reduct_standard_filter(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "filter");

    reduct_handle_t list = argv[0];
    reduct_handle_t callable = argv[1];

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(list), "filter: expected list, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(list));
    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_CALLABLE(callable), "filter: expected callable, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(callable));

    reduct_list_t* sourceList = REDUCT_HANDLE_TO_LIST(list);
    if (sourceList->length < REDUCT_STANDARD_PARALLEL_MIN)
    {
        REDUCT_SCRATCH_GET(reduct, buf, reduct_handle_t, sourceList->length);
        size_t count = 0;

        for (size_t i = 0; i < sourceList->length; i++)
        {
            reduct_handle_t result = reduct_eval_call(reduct, callable, 1, &sourceList->handles[i]);
            if (REDUCT_HANDLE_IS_TRUTHY(result))
            {
                buf[count++] = sourceList->handles[i];
            }
        }

        reduct_list_t* filtered = reduct_list_new_handles(reduct, count, buf);
        REDUCT_SCRATCH_PUT(reduct, buf);

        return REDUCT_HANDLE_FROM_LIST(filtered);
    }

    size_t chunkSize = reduct_standard_chunk_size(reduct, sourceList->length);
    size_t chunkCount = (sourceList->length + chunkSize - 1) / chunkSize;

    reduct_error_t error = REDUCT_ERROR();
    _Atomic(bool) failed = false;

    REDUCT_SCRATCH_GET(reduct, tasks, reduct_standard_task_t, chunkCount);
    REDUCT_SCRATCH_GET(reduct, kept, reduct_handle_t, sourceList->length);

    for (size_t i = 0; i < chunkCount; i++)
    {
        size_t start = i * chunkSize;
        size_t end = REDUCT_MIN(start + chunkSize, sourceList->length);

        reduct_standard_task_init(&tasks[i], sourceList, callable, kept, start, end, &error, &failed);
        reduct_standard_task_dispatch(reduct, &tasks[i], reduct_standard_filter_worker);
    }

    for (size_t i = 0; i < chunkCount; i++)
    {
        reduct_task_join(reduct, tasks[i].id);
    }

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        REDUCT_SCRATCH_PUT(reduct, kept);
        REDUCT_SCRATCH_PUT(reduct, tasks);
        REDUCT_ERROR_RETHROW(reduct, &error);
    }

    size_t filteredCount = 0;

    for (size_t i = 0; i < chunkCount; i++)
    {
        filteredCount += tasks[i].count;
    }

    size_t offset = 0;

    for (size_t i = 0; i < chunkCount; i++)
    {
        if (tasks[i].count > 0)
        {
            memmove(&kept[offset], &kept[tasks[i].start], tasks[i].count * sizeof(reduct_handle_t));
            offset += tasks[i].count;
        }
    }

    reduct_list_t* filtered = reduct_list_new_handles(reduct, filteredCount, kept);

    REDUCT_SCRATCH_PUT(reduct, kept);
    REDUCT_SCRATCH_PUT(reduct, tasks);

    return REDUCT_HANDLE_FROM_LIST(filtered);
}

static reduct_handle_t reduct_standard_reduce(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 2, 3, "reduce");

    reduct_handle_t list = argv[0];

    bool hasInitial = argc == 3;
    reduct_handle_t initial = hasInitial ? argv[1] : REDUCT_HANDLE_NONE();
    reduct_handle_t callable = argv[hasInitial ? 2 : 1];

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(list), "reduce: expected list, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(list));
    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_CALLABLE(callable), "reduce: expected callable, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(callable));

    reduct_list_t* sourceList = REDUCT_HANDLE_TO_LIST(list);

    size_t start = 0;
    reduct_handle_t accumulator = initial;

    if (!hasInitial)
    {
        if (sourceList->length == 0)
        {
            return REDUCT_HANDLE_NONE();
        }

        accumulator = sourceList->handles[0];
        start = 1;
    }

    REDUCT_HANDLE_RETAIN(reduct, accumulator);

    for (size_t i = start; i < sourceList->length; i++)
    {
        reduct_handle_t args[2] = {accumulator, sourceList->handles[i]};
        reduct_handle_t result = reduct_eval_call(reduct, callable, 2, args);

        REDUCT_HANDLE_RETAIN(reduct, result);
        REDUCT_HANDLE_RELEASE(reduct, accumulator);

        accumulator = result;
    }

    REDUCT_HANDLE_RELEASE(reduct, accumulator);

    return accumulator;
}

static reduct_handle_t reduct_standard_apply(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "apply");

    reduct_handle_t list = argv[0];
    reduct_handle_t callable = argv[1];

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(list), "apply: expected list, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(list));
    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_CALLABLE(callable), "apply: expected callable, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(callable));

    reduct_list_t* sourceList = REDUCT_HANDLE_TO_LIST(list);
    if (sourceList->length == 0)
    {
        return reduct_eval_call(reduct, callable, 0, NULL);
    }

    return reduct_eval_call(reduct, callable, sourceList->length, sourceList->handles);
}

static inline reduct_handle_t reduct_standard_eval_maybe_call(reduct_t* reduct, reduct_handle_t fn, reduct_handle_t arg)
{
    if (REDUCT_HANDLE_IS_NONE(fn))
    {
        return arg;
    }
    else
    {
        return reduct_eval_call(reduct, fn, 1, &arg);
    }
}

#define REDUCT_ANY_ALL_IMPL(_label, _name, _predicate, _found, _missing) \
    static reduct_handle_t _name(reduct_t* reduct, size_t argc, reduct_handle_t* argv) \
    { \
        REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 1, 2, _label); \
        reduct_handle_t listHandle = argv[0]; \
        reduct_handle_t callable = argc == 2 ? argv[1] : REDUCT_HANDLE_NONE(); \
        REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(listHandle), _label ": expected list, got %s", \
            REDUCT_HANDLE_GET_TYPE_STRING(listHandle)); \
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(listHandle); \
        reduct_handle_t fn = callable; \
        for (size_t i = 0; i < list->length; i++) \
        { \
            reduct_handle_t result = reduct_standard_eval_maybe_call(reduct, fn, list->handles[i]); \
            if (_predicate) \
            { \
                return (_found); \
            } \
        } \
        return (_missing); \
    }

/// Return the item that satisfied the condition, so the result carries information rather than a flag.
REDUCT_ANY_ALL_IMPL("any?", reduct_standard_any, REDUCT_HANDLE_IS_TRUTHY(result), list->handles[i],
    REDUCT_HANDLE_NONE())
REDUCT_ANY_ALL_IMPL("all?", reduct_standard_all, !REDUCT_HANDLE_IS_TRUTHY(result), REDUCT_HANDLE_FALSE(),
    REDUCT_HANDLE_TRUE())

static void reduct_standard_sort_merge(reduct_t* reduct, reduct_handle_t callable, reduct_handle_t* a, size_t left,
    size_t right, size_t end, reduct_handle_t* b)
{
    size_t i = left;
    size_t j = right;

    for (size_t k = left; k < end; k++)
    {
        bool useLeft = false;
        if (i < right)
        {
            if (j >= end)
            {
                useLeft = true;
            }
            else
            {
                if (!REDUCT_HANDLE_IS_NONE(callable))
                {
                    reduct_handle_t args[2] = {a[i], a[j]};
                    reduct_handle_t res = reduct_eval_call(reduct, callable, 2, args);
                    if (REDUCT_HANDLE_IS_TRUTHY(res))
                    {
                        useLeft = true;
                    }
                }
                else
                {
                    if (reduct_handle_compare(reduct, a[i], a[j]) <= 0)
                    {
                        useLeft = true;
                    }
                }
            }
        }

        if (useLeft)
        {
            b[k] = a[i];
            i++;
        }
        else
        {
            b[k] = a[j];
            j++;
        }
    }
}

static reduct_handle_t reduct_standard_sort(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 1, 2, "sort");

    reduct_handle_t list = argv[0];

    reduct_handle_t callable = argc == 2 ? argv[1] : REDUCT_HANDLE_NONE();

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(list), "sort: expected list, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(list));
    reduct_list_t* listVal = REDUCT_HANDLE_TO_LIST(list);

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_NONE(callable) || REDUCT_HANDLE_IS_CALLABLE(callable),
        "sort: expected callable, got %s", REDUCT_HANDLE_GET_TYPE_STRING(callable));

    size_t len = listVal->length;
    if (len <= 1)
    {
        return list;
    }

    REDUCT_SCRATCH_GET(reduct, a, reduct_handle_t, len);
    REDUCT_SCRATCH_GET(reduct, b, reduct_handle_t, len);

    memcpy(a, listVal->handles, len * sizeof(reduct_handle_t));

    reduct_handle_t* src = a;
    reduct_handle_t* dst = b;
    for (size_t width = 1; width < listVal->length; width *= 2)
    {
        for (size_t i = 0; i < listVal->length; i += 2 * width)
        {
            size_t left = i;
            size_t right = REDUCT_MIN(i + width, len);
            size_t end = REDUCT_MIN(i + 2 * width, len);
            reduct_standard_sort_merge(reduct, callable, src, left, right, end, dst);
        }
        reduct_handle_t* temp = src;
        src = dst;
        dst = temp;
    }

    reduct_list_t* resultList = reduct_list_new_handles(reduct, len, src);

    REDUCT_SCRATCH_PUT(reduct, a);
    REDUCT_SCRATCH_PUT(reduct, b);
    return REDUCT_HANDLE_FROM_LIST(resultList);
}

#define REDUCT_STANDARD_INDEX_MAX ((int64_t)UINT32_MAX)

static inline bool reduct_standard_handle_resolve_index(reduct_t* reduct, reduct_handle_t index, size_t length,
    size_t* outIndex)
{
    double value = reduct_handle_require_number(reduct, index);

    if (!(value >= -(double)REDUCT_STANDARD_INDEX_MAX) || !(value <= (double)REDUCT_STANDARD_INDEX_MAX))
    {
        return false;
    }

    int64_t resolved = (int64_t)value;

    if (resolved < 0)
    {
        resolved += (int64_t)length;
    }

    if (resolved < 0 || resolved > REDUCT_STANDARD_INDEX_MAX)
    {
        return false;
    }

    *outIndex = (size_t)resolved;

    return true;
}

static inline size_t reduct_standard_sequence_clamp_index(reduct_t* reduct, reduct_handle_t index, size_t length,
    size_t fallback)
{
    size_t resolved = 0;

    if (!reduct_standard_handle_resolve_index(reduct, index, length, &resolved))
    {
        return fallback;
    }

    return REDUCT_MIN(resolved, length);
}

static inline void reduct_standard_sequence_normalize_range(reduct_t* reduct, reduct_handle_t startHandle,
    reduct_handle_t endHandle, size_t length, size_t* outStart, size_t* outEnd)
{
    *outStart = reduct_standard_sequence_clamp_index(reduct, startHandle, length, 0);
    *outEnd = REDUCT_HANDLE_IS_NONE(endHandle) ? length
                                              : reduct_standard_sequence_clamp_index(reduct, endHandle, length, length);
}

static reduct_handle_t reduct_standard_len(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "len");
    assert(reduct != NULL);
    assert(argv != NULL || argc == 0);

    size_t total = 0;
    for (size_t i = 0; i < argc; i++)
    {
        total += reduct_handle_len(reduct, argv[i]);
    }
    return REDUCT_HANDLE_FROM_NUMBER((double)total);
}

static reduct_handle_t reduct_standard_concat(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "concat");
    assert(reduct != NULL);
    assert(argv != NULL || argc == 0);

    if (argc == 1)
    {
        return argv[0];
    }

    bool resultIsList = false;
    for (size_t i = 0; i < argc; i++)
    {
        if (REDUCT_HANDLE_IS_LIST(argv[i]))
        {
            resultIsList = true;
            continue;
        }
        REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_STRING(argv[i]), "concat: expected list or string, got %s",
            REDUCT_HANDLE_GET_TYPE_STRING(argv[i]));
    }

    if (resultIsList)
    {
        if (argc == 2)
        {
            if (REDUCT_HANDLE_IS_LIST(argv[0]) && REDUCT_HANDLE_IS_LIST(argv[1]))
            {
                return REDUCT_HANDLE_FROM_LIST(
                    reduct_list_concat(reduct, REDUCT_HANDLE_TO_LIST(argv[0]), REDUCT_HANDLE_TO_LIST(argv[1])));
            }

            if (REDUCT_HANDLE_IS_LIST(argv[0]))
            {
                return REDUCT_HANDLE_FROM_LIST(reduct_list_append(reduct, REDUCT_HANDLE_TO_LIST(argv[0]), argv[1]));
            }

            if (REDUCT_HANDLE_IS_LIST(argv[1]))
            {
                return REDUCT_HANDLE_FROM_LIST(reduct_list_prepend(reduct, REDUCT_HANDLE_TO_LIST(argv[1]), argv[0]));
            }
        }

        size_t totalCount = 0;
        for (size_t i = 0; i < argc; i++)
        {
            totalCount += REDUCT_HANDLE_IS_LIST(argv[i]) ? REDUCT_HANDLE_TO_LIST(argv[i])->length : 1;
        }

        reduct_list_t* newList = reduct_list_new(reduct, totalCount);
        size_t offset = 0;
        for (size_t i = 0; i < argc; i++)
        {
            if (REDUCT_HANDLE_IS_LIST(argv[i]))
            {
                reduct_list_t* src = REDUCT_HANDLE_TO_LIST(argv[i]);
                if (src->length > 0)
                {
                    memcpy(newList->handles + offset, src->handles, src->length * sizeof(reduct_handle_t));
                    offset += src->length;
                }
            }
            else
            {
                newList->handles[offset++] = argv[i];
            }
        }

        assert(offset == totalCount);

        return REDUCT_HANDLE_FROM_LIST(newList);
    }

    size_t totalLen = 0;
    for (size_t i = 0; i < argc; i++)
    {
        totalLen += reduct_handle_as_item(reduct, argv[i])->length;
    }

    if (totalLen == 0)
    {
        return REDUCT_HANDLE_FROM_STRING(reduct_string_new_quoted(reduct, 0));
    }

    reduct_string_t* first = reduct_handle_as_string(reduct, argv[0]);
    if (totalLen == first->length)
    {
        return argv[0];
    }

    reduct_string_t* result = reduct_string_superstr(reduct, first, totalLen);
    char* dst = result->chars + first->length;
    for (size_t i = 1; i < argc; i++)
    {
        reduct_string_t* src = reduct_handle_as_string(reduct, argv[i]);
        memcpy(dst, src->chars, src->length);
        dst += src->length;
    }

    return REDUCT_HANDLE_FROM_STRING(result);
}

static reduct_handle_t reduct_standard_append(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "append");
    assert(reduct != NULL);
    assert(argv != NULL || argc == 0);

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(argv[0]), "append: expected list, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(argv[0]));

    if (argc == 1)
    {
        return argv[0];
    }

    if (argc == 2)
    {
        return REDUCT_HANDLE_FROM_LIST(reduct_list_append(reduct, REDUCT_HANDLE_TO_LIST(argv[0]), argv[1]));
    }

    reduct_list_t* list = REDUCT_HANDLE_TO_LIST(argv[0]);

    size_t extra = argc - 1;
    reduct_list_t* newList = reduct_list_new(reduct, list->length + extra);

    if (list->length > 0)
    {
        memcpy(newList->handles, list->handles, list->length * sizeof(reduct_handle_t));
    }

    for (size_t i = 0; i < extra; i++)
    {
        newList->handles[list->length + i] = argv[i + 1];
    }

    return REDUCT_HANDLE_FROM_LIST(newList);
}

static reduct_handle_t reduct_standard_prepend(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "prepend");
    assert(reduct != NULL);
    assert(argv != NULL || argc == 0);

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(argv[0]), "prepend: expected list, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(argv[0]));

    if (argc == 1)
    {
        return argv[0];
    }

    if (argc == 2)
    {
        return REDUCT_HANDLE_FROM_LIST(reduct_list_prepend(reduct, REDUCT_HANDLE_TO_LIST(argv[0]), argv[1]));
    }

    reduct_list_t* list = REDUCT_HANDLE_TO_LIST(argv[0]);
    size_t extra = argc - 1;
    reduct_list_t* newList = reduct_list_new(reduct, list->length + extra);

    for (size_t i = 0; i < extra; i++)
    {
        newList->handles[i] = argv[i + 1];
    }

    if (list->length > 0)
    {
        memcpy(newList->handles + extra, list->handles, list->length * sizeof(reduct_handle_t));
    }

    return REDUCT_HANDLE_FROM_LIST(newList);
}

static inline reduct_handle_t reduct_standard_sequence_edge(reduct_t* reduct, reduct_handle_t handle, bool first)
{
    if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        if (list->length == 0)
        {
            return REDUCT_HANDLE_NONE();
        }

        size_t index = first ? 0 : list->length - 1;
        return list->handles[index];
    }

    if (REDUCT_HANDLE_IS_STRING(handle))
    {
        reduct_string_t* string = reduct_handle_as_string(reduct, handle);
        if (string->length == 0)
        {
            return REDUCT_HANDLE_NONE();
        }

        size_t index = first ? 0 : string->length - 1;
        return REDUCT_HANDLE_FROM_STRING(reduct_string_substr(reduct, string, index, 1));
    }

    return REDUCT_HANDLE_NONE();
}

static reduct_handle_t reduct_standard_first(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "first");

    reduct_handle_t handle = argv[0];

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(handle) || REDUCT_HANDLE_IS_STRING(handle),
        "first: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
    return reduct_standard_sequence_edge(reduct, handle, true);
}

static reduct_handle_t reduct_standard_last(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "last");

    reduct_handle_t handle = argv[0];

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(handle) || REDUCT_HANDLE_IS_STRING(handle),
        "last: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
    return reduct_standard_sequence_edge(reduct, handle, false);
}

static inline reduct_handle_t reduct_standard_sequence_empty(reduct_t* reduct, reduct_item_t* item)
{
    switch (item->type)
    {
    case REDUCT_ITEM_TYPE_LIST:
    {
        return REDUCT_HANDLE_CREATE_LIST(reduct, 0);
    }
    case REDUCT_ITEM_TYPE_STRING:
    {
        return REDUCT_HANDLE_CREATE_STRING(reduct, "");
    }
    default:
    {
        REDUCT_ERROR_THROW(reduct, "expected list or string, got %s", reduct_item_type_str(item));
        return REDUCT_HANDLE_NONE();
    }
    }
}

static inline reduct_handle_t reduct_standard_sequence_trim(reduct_t* reduct, reduct_handle_t handle, bool rest)
{
    reduct_item_t* item = reduct_handle_as_item(reduct, handle);

    if (item->length <= 1)
    {
        return reduct_standard_sequence_empty(reduct, item);
    }

    size_t start = rest ? 1 : 0;
    size_t end = rest ? item->length : item->length - 1;

    switch (item->type)
    {
    case REDUCT_ITEM_TYPE_LIST:
    {
        return REDUCT_HANDLE_FROM_LIST(reduct_list_slice(reduct, &item->list, start, end));
    }
    case REDUCT_ITEM_TYPE_STRING:
    {
        return REDUCT_HANDLE_FROM_STRING(reduct_string_substr(reduct, &item->string, start, end - start));
    }
    default:
        REDUCT_ERROR_THROW(reduct, "trim: expected list or string, got %s", reduct_item_type_str(item));
    }
}

static reduct_handle_t reduct_standard_rest(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "rest");

    reduct_handle_t handle = argv[0];

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(handle) || REDUCT_HANDLE_IS_STRING(handle),
        "rest: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
    return reduct_standard_sequence_trim(reduct, handle, true);
}

static reduct_handle_t reduct_standard_init(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "init");

    reduct_handle_t handle = argv[0];

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(handle) || REDUCT_HANDLE_IS_STRING(handle),
        "init: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
    return reduct_standard_sequence_trim(reduct, handle, false);
}

reduct_handle_t reduct_standard_nth(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 2, 3, "nth");

    reduct_handle_t handle = argv[0];
    reduct_handle_t index = argv[1];

    reduct_handle_t defaultVal = argc == 3 ? argv[2] : REDUCT_HANDLE_NONE();

    if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        size_t n = 0;
        if (!reduct_standard_handle_resolve_index(reduct, index, list->length, &n) || n >= list->length)
        {
            return defaultVal;
        }

        return list->handles[n];
    }

    if (REDUCT_HANDLE_IS_STRING(handle))
    {
        reduct_string_t* string = reduct_handle_as_string(reduct, handle);
        size_t n = 0;
        if (!reduct_standard_handle_resolve_index(reduct, index, string->length, &n) || n >= string->length)
        {
            return defaultVal;
        }

        return REDUCT_HANDLE_FROM_STRING(reduct_string_substr(reduct, string, n, 1));
    }

    REDUCT_ERROR_THROW(reduct, "nth: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
}

static reduct_handle_t reduct_standard_assoc(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 3, 4, "assoc");

    reduct_handle_t handle = argv[0];
    reduct_handle_t index = argv[1];
    reduct_handle_t value = argv[2];

    reduct_handle_t fillVal = argc == 4 ? argv[3] : REDUCT_HANDLE_NONE();

    if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        size_t n = 0;

        if (!reduct_standard_handle_resolve_index(reduct, index, list->length, &n))
        {
            REDUCT_ERROR_THROW(reduct, "assoc: index is out of range");
        }

        if (n >= list->length && REDUCT_HANDLE_IS_NONE(fillVal))
        {
            REDUCT_ERROR_THROW(reduct, "assoc: index %zu out of range for list and no fill value provided", n);
        }

        size_t newLen = REDUCT_MAX(list->length, n + 1);
        reduct_list_t* newList = reduct_list_new(reduct, newLen);
        if (list->length > 0)
        {
            memcpy(newList->handles, list->handles, list->length * sizeof(reduct_handle_t));
        }

        for (size_t i = list->length; i < n; i++)
        {
            newList->handles[i] = fillVal;
        }

        newList->handles[n] = value;
        return REDUCT_HANDLE_FROM_LIST(newList);
    }

    if (REDUCT_HANDLE_IS_STRING(handle))
    {
        reduct_string_t* string = reduct_handle_as_string(reduct, handle);
        size_t n = 0;

        if (!reduct_standard_handle_resolve_index(reduct, index, string->length, &n))
        {
            REDUCT_ERROR_THROW(reduct, "assoc: index is out of range");
        }

        if (n > string->length && REDUCT_HANDLE_IS_NONE(fillVal))
        {
            REDUCT_ERROR_THROW(reduct, "assoc: index %zu out of range for string and no fill value provided", n);
        }

        reduct_string_t* val = reduct_handle_as_string(reduct, value);
        reduct_string_t* fill =
            (n > string->length && !REDUCT_HANDLE_IS_NONE(fillVal)) ? reduct_handle_as_string(reduct, fillVal) : NULL;

        size_t prefixLen = REDUCT_MIN(string->length, n);
        size_t fillCount = (n > string->length) ? n - string->length : 0;
        size_t suffixStart = n + 1;
        size_t suffixLen = (suffixStart < string->length) ? string->length - suffixStart : 0;
        size_t fillLen = (fill != NULL) ? fill->length : 0;

        if (fillLen == 0)
        {
            fillCount = 0;
        }
        else
        {
            REDUCT_ERROR_ASSERT(reduct, fillCount <= (size_t)UINT32_MAX / fillLen,
                "assoc: the resulting string would be too long");
        }

        size_t resultLen = prefixLen + val->length + suffixLen + fillCount * fillLen;

        reduct_string_t* result = reduct_string_new_quoted(reduct, resultLen);
        char* dst = result->chars;

        if (prefixLen > 0)
        {
            memcpy(dst, string->chars, prefixLen);
            dst += prefixLen;
        }

        for (size_t i = 0; i < fillCount && fill; i++)
        {
            memcpy(dst, fill->chars, fill->length);
            dst += fill->length;
        }

        memcpy(dst, val->chars, val->length);
        dst += val->length;

        if (suffixLen > 0)
        {
            memcpy(dst, string->chars + suffixStart, suffixLen);
        }

        return REDUCT_HANDLE_FROM_STRING(result);
    }

    REDUCT_ERROR_THROW(reduct, "assoc: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
}

static reduct_handle_t reduct_standard_dissoc(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "dissoc");

    reduct_handle_t handle = argv[0];

    reduct_handle_t index = argv[1];

    if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        size_t n = 0;
        if (!reduct_standard_handle_resolve_index(reduct, index, list->length, &n) || n >= list->length)
        {
            return handle;
        }

        reduct_list_t* newList = reduct_list_new(reduct, list->length - 1);
        if (n > 0)
        {
            memcpy(newList->handles, list->handles, n * sizeof(reduct_handle_t));
        }
        if (n + 1 < list->length)
        {
            memcpy(newList->handles + n, list->handles + n + 1, (list->length - n - 1) * sizeof(reduct_handle_t));
        }
        return REDUCT_HANDLE_FROM_LIST(newList);
    }

    if (REDUCT_HANDLE_IS_STRING(handle))
    {
        reduct_string_t* string = reduct_handle_as_string(reduct, handle);
        size_t n = 0;
        if (!reduct_standard_handle_resolve_index(reduct, index, string->length, &n) || n >= string->length)
        {
            return handle;
        }

        reduct_string_t* result = reduct_string_new_quoted(reduct, string->length - 1);
        char* dst = result->chars;

        if (n > 0)
        {
            memcpy(dst, string->chars, n);
            dst += n;
        }
        if (n + 1 < string->length)
        {
            memcpy(dst, string->chars + n + 1, string->length - n - 1);
        }

        return REDUCT_HANDLE_FROM_STRING(result);
    }

    REDUCT_ERROR_THROW(reduct, "dissoc: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
}

static reduct_handle_t reduct_standard_update(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 3, 4, "update");

    reduct_handle_t handle = argv[0];
    reduct_handle_t index = argv[1];
    reduct_handle_t callable = argv[2];

    reduct_handle_t fillVal = argc == 4 ? argv[3] : REDUCT_HANDLE_NONE();

    reduct_handle_t nthArgs[3] = {handle, index, fillVal};
    reduct_handle_t currentVal = reduct_standard_nth(reduct, 3, nthArgs);
    reduct_handle_t newVal = reduct_eval_call(reduct, callable, 1, &currentVal);
    reduct_handle_t assocArgs[4] = {handle, index, newVal, fillVal};
    return reduct_standard_assoc(reduct, 4, assocArgs);
}

static reduct_handle_t reduct_standard_index_of(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "index-of");

    reduct_handle_t handle = argv[0];

    reduct_handle_t target = argv[1];

    if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        for (size_t i = 0; i < list->length; i++)
        {
            if (reduct_handle_compare(reduct, list->handles[i], target) == 0)
            {
                return REDUCT_HANDLE_FROM_NUMBER((double)i);
            }
        }
        return REDUCT_HANDLE_NONE();
    }

    if (REDUCT_HANDLE_IS_STRING(handle))
    {
        const char* srcStr;
        size_t srcLen;
        reduct_handle_string_data(reduct, handle, &srcStr, &srcLen);

        const char* targetStr;
        size_t targetLen;
        reduct_handle_string_data(reduct, target, &targetStr, &targetLen);

        if (targetLen == 0)
        {
            return REDUCT_HANDLE_NONE();
        }

        if (targetLen <= srcLen)
        {
            for (size_t i = 0; i <= srcLen - targetLen; i++)
            {
                if (memcmp(srcStr + i, targetStr, targetLen) == 0)
                {
                    return REDUCT_HANDLE_FROM_NUMBER((double)i);
                }
            }
        }
        return REDUCT_HANDLE_NONE();
    }

    REDUCT_ERROR_THROW(reduct, "index-of: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
}

static reduct_handle_t reduct_standard_reverse(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "reverse");

    reduct_handle_t handle = argv[0];

    if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        size_t len = list->length;
        reduct_list_t* newList = reduct_list_new(reduct, len);
        for (size_t i = 0; i < len; i++)
        {
            newList->handles[i] = list->handles[len - 1 - i];
        }
        return REDUCT_HANDLE_FROM_LIST(newList);
    }

    if (REDUCT_HANDLE_IS_STRING(handle))
    {
        reduct_string_t* string = reduct_handle_as_string(reduct, handle);
        size_t len = string->length;
        if (len <= 1)
        {
            return handle;
        }

        reduct_string_t* result = reduct_string_new_quoted(reduct, len);
        const char* src = string->chars;
        char* dst = result->chars;

        for (size_t i = 0; i < len; i++)
        {
            dst[i] = src[len - 1 - i];
        }

        return REDUCT_HANDLE_FROM_STRING(result);
    }

    REDUCT_ERROR_THROW(reduct, "reverse: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
}

static reduct_handle_t reduct_standard_slice(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 2, 3, "slice");

    reduct_handle_t handle = argv[0];
    reduct_handle_t start = argv[1];

    reduct_handle_t end = argc == 3 ? argv[2] : REDUCT_HANDLE_NONE();

    if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        size_t startVal;
        size_t endVal;
        reduct_standard_sequence_normalize_range(reduct, start, end, list->length, &startVal, &endVal);
        if (startVal >= endVal)
        {
            return REDUCT_HANDLE_CREATE_LIST(reduct, 0);
        }
        return REDUCT_HANDLE_FROM_LIST(reduct_list_slice(reduct, list, startVal, endVal));
    }

    if (REDUCT_HANDLE_IS_STRING(handle))
    {
        reduct_string_t* string = reduct_handle_as_string(reduct, handle);
        size_t startVal;
        size_t endVal;
        reduct_standard_sequence_normalize_range(reduct, start, end, string->length, &startVal, &endVal);
        if (startVal >= endVal)
        {
            return REDUCT_HANDLE_CREATE_STRING(reduct, "");
        }
        return REDUCT_HANDLE_FROM_STRING(reduct_string_substr(reduct, string, startVal, endVal - startVal));
    }

    REDUCT_ERROR_THROW(reduct, "slice: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
}

static void reduct_standard_flatten_impl(reduct_t* reduct, reduct_handle_t handle, int64_t depth, reduct_handle_t** buf,
    size_t* count, size_t* capacity)
{
    if (depth == 0 || !REDUCT_HANDLE_IS_LIST(handle))
    {
        if (*count >= *capacity)
        {
            *capacity = (*capacity == 0) ? 16 : (*capacity * 2);
            REDUCT_SCRATCH_GROW(reduct, *buf, reduct_handle_t, *capacity);
        }
        (*buf)[(*count)++] = handle;
        return;
    }

    reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
    for (size_t i = 0; i < list->length; i++)
    {
        reduct_standard_flatten_impl(reduct, list->handles[i], depth - 1, buf, count, capacity);
    }
}

static reduct_handle_t reduct_standard_flatten(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 1, 2, "flatten");

    reduct_handle_t handle = argv[0];

    reduct_handle_t depth = argc == 2 ? argv[1] : REDUCT_HANDLE_NONE();

    if (!REDUCT_HANDLE_IS_LIST(handle))
    {
        return handle;
    }

    int64_t depthVal = -1;
    if (!REDUCT_HANDLE_IS_NONE(depth))
    {
        depthVal = (int64_t)reduct_handle_require_number(reduct, depth);
    }

    if (depthVal == 0)
    {
        return handle;
    }

    size_t count = 0;
    size_t capacity = 16;
    REDUCT_SCRATCH_GET(reduct, buf, reduct_handle_t, capacity);

    reduct_standard_flatten_impl(reduct, handle, depthVal, &buf, &count, &capacity);

    reduct_list_t* result = reduct_list_new_handles(reduct, count, buf);
    REDUCT_SCRATCH_PUT(reduct, buf);

    return REDUCT_HANDLE_FROM_LIST(result);
}

static reduct_handle_t reduct_standard_contains(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "contains?");

    reduct_handle_t handle = argv[0];
    reduct_handle_t target = argv[1];

    reduct_handle_t indexOfArgs[2] = {handle, target};
    reduct_handle_t index = reduct_standard_index_of(reduct, 2, indexOfArgs);
    return REDUCT_HANDLE_FROM_BOOL(!REDUCT_HANDLE_IS_NONE(index));
}

static reduct_handle_t reduct_standard_replace(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "replace");

    reduct_handle_t handle = argv[0];
    reduct_handle_t oldVal = argv[1];

    reduct_handle_t newVal = argv[2];

    if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        reduct_list_t* result = reduct_list_new(reduct, list->length);

        for (size_t i = 0; i < list->length; i++)
        {
            result->handles[i] =
                (reduct_handle_compare(reduct, list->handles[i], oldVal) == 0) ? newVal : list->handles[i];
        }

        return REDUCT_HANDLE_FROM_LIST(result);
    }

    if (REDUCT_HANDLE_IS_STRING(handle))
    {
        const char* oldStr;
        size_t oldLen;
        reduct_handle_string_data(reduct, oldVal, &oldStr, &oldLen);

        const char* newStr;
        size_t newLen;
        reduct_handle_string_data(reduct, newVal, &newStr, &newLen);

        const char* str;
        size_t len;
        reduct_handle_string_data(reduct, handle, &str, &len);

        if (oldLen == 0 || oldLen > len)
        {
            return handle;
        }

        size_t matchCount = 0;
        for (size_t i = 0; i <= len - oldLen;)
        {
            if (memcmp(str + i, oldStr, oldLen) == 0)
            {
                matchCount++;
                i += oldLen;
            }
            else
            {
                i++;
            }
        }

        size_t resultLen = len - matchCount * oldLen + matchCount * newLen;
        reduct_string_t* result = reduct_string_new_quoted(reduct, resultLen);
        char* dst = result->chars;

        size_t lastPos = 0;
        for (size_t i = 0; i <= len - oldLen;)
        {
            if (memcmp(str + i, oldStr, oldLen) == 0)
            {
                if (i > lastPos)
                {
                    memcpy(dst, str + lastPos, i - lastPos);
                    dst += i - lastPos;
                }
                memcpy(dst, newStr, newLen);
                dst += newLen;
                i += oldLen;
                lastPos = i;
            }
            else
            {
                i++;
            }
        }

        if (lastPos < len)
        {
            memcpy(dst, str + lastPos, len - lastPos);
        }

        return REDUCT_HANDLE_FROM_STRING(result);
    }

    REDUCT_ERROR_THROW(reduct, "replace: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));
}

static reduct_handle_t reduct_standard_unique(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "unique");

    reduct_handle_t handle = argv[0];

    if (!REDUCT_HANDLE_IS_LIST(handle))
    {
        return handle;
    }

    reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
    REDUCT_SCRATCH_GET(reduct, buf, reduct_handle_t, list->length);

    size_t count = 0;
    for (size_t i = 0; i < list->length; i++)
    {
        reduct_handle_t current = list->handles[i];
        bool found = false;
        for (size_t j = 0; j < count; j++)
        {
            if (reduct_handle_compare(reduct, current, buf[j]) == 0)
            {
                found = true;
                break;
            }
        }

        if (!found)
        {
            buf[count++] = current;
        }
    }

    reduct_handle_t result = REDUCT_HANDLE_CREATE_HANDLES(reduct, count, buf);
    REDUCT_SCRATCH_PUT(reduct, buf);
    return result;
}

static reduct_handle_t reduct_standard_chunk(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "chunk");

    reduct_handle_t handle = argv[0];
    reduct_handle_t size = argv[1];

    if (!REDUCT_HANDLE_IS_LIST(handle))
    {
        return handle;
    }

    int64_t n = (int64_t)reduct_handle_require_number(reduct, size);
    REDUCT_ERROR_ASSERT(reduct, n > 0, "chunk: size must be positive, got %lld", n);

    reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);

    size_t chunkSize = (size_t)REDUCT_MIN((uint64_t)n, (uint64_t)UINT32_MAX);
    size_t chunkCount = (list->length + chunkSize - 1) / chunkSize;

    reduct_list_t* result = reduct_list_new(reduct, chunkCount);
    for (size_t i = 0; i < list->length; i += chunkSize)
    {
        size_t end = REDUCT_MIN(i + chunkSize, list->length);
        reduct_list_t* chunk = reduct_list_slice(reduct, list, i, end);
        result->handles[i / chunkSize] = REDUCT_HANDLE_FROM_LIST(chunk);
    }

    return REDUCT_HANDLE_FROM_LIST(result);
}

static reduct_handle_t reduct_standard_find(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "find");

    reduct_handle_t handle = argv[0];
    reduct_handle_t callable = argv[1];

    if (!REDUCT_HANDLE_IS_LIST(handle))
    {
        return REDUCT_HANDLE_NONE();
    }

    reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);

    if (list->length < REDUCT_STANDARD_PARALLEL_MIN)
    {
        for (size_t i = 0; i < list->length; i++)
        {
            reduct_handle_t current = list->handles[i];
            reduct_handle_t result = reduct_eval_call(reduct, callable, 1, &current);
            if (REDUCT_HANDLE_IS_TRUTHY(result))
            {
                return current;
            }
        }

        return REDUCT_HANDLE_NONE();
    }

    size_t chunkSize = reduct_standard_chunk_size(reduct, list->length);
    size_t chunkCount = (list->length + chunkSize - 1) / chunkSize;

    reduct_error_t error = REDUCT_ERROR();
    _Atomic(bool) failed = false;

    REDUCT_SCRATCH_GET(reduct, tasks, reduct_standard_task_t, chunkCount);

    for (size_t i = 0; i < chunkCount; i++)
    {
        size_t start = i * chunkSize;
        size_t end = REDUCT_MIN(start + chunkSize, list->length);

        reduct_standard_task_init(&tasks[i], list, callable, NULL, start, end, &error, &failed);
        reduct_standard_task_dispatch(reduct, &tasks[i], reduct_standard_find_worker);
    }

    for (size_t i = 0; i < chunkCount; i++)
    {
        reduct_task_join(reduct, tasks[i].id);
    }

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        REDUCT_SCRATCH_PUT(reduct, tasks);
        REDUCT_ERROR_RETHROW(reduct, &error);
    }

    reduct_handle_t found = REDUCT_HANDLE_NONE();

    for (size_t i = 0; i < chunkCount; i++)
    {
        if (tasks[i].match != SIZE_MAX)
        {
            found = list->handles[tasks[i].match];
            break;
        }
    }

    REDUCT_SCRATCH_PUT(reduct, tasks);
    return found;
}

static reduct_string_t* reduct_standard_alist_key(reduct_t* reduct, reduct_handle_t key)
{
    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_STRING(key), "association list key must be a string, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(key));

    return reduct_string_ensure_interned(reduct, REDUCT_HANDLE_TO_STRING(key));
}

static reduct_handle_t reduct_standard_list_find_entry(reduct_t* reduct, reduct_list_t* list, reduct_handle_t key)
{
    reduct_string_t* internedKey = reduct_standard_alist_key(reduct, key);

    for (size_t i = 0; i < list->length; i++)
    {
        if (REDUCT_UNLIKELY(!REDUCT_HANDLE_IS_LIST(list->handles[i])))
        {
            continue;
        }

        reduct_list_t* entry = REDUCT_HANDLE_TO_LIST(list->handles[i]);
        if (REDUCT_UNLIKELY(entry->length < 1))
        {
            continue;
        }

        reduct_handle_t entryKey = entry->handles[0];
        if (REDUCT_UNLIKELY(!REDUCT_HANDLE_IS_STRING(entryKey)))
        {
            continue;
        }

        reduct_string_t* entryKeyInterned = reduct_string_ensure_interned(reduct, REDUCT_HANDLE_TO_STRING(entryKey));
        if (internedKey == entryKeyInterned)
        {
            return list->handles[i];
        }
    }

    return REDUCT_HANDLE_NONE();
}

static inline reduct_list_t* reduct_standard_find_pair(reduct_t* reduct, reduct_list_t* list, reduct_handle_t key)
{
    reduct_handle_t entry = reduct_standard_list_find_entry(reduct, list, key);
    if (REDUCT_HANDLE_IS_NONE(entry))
    {
        return NULL;
    }

    reduct_list_t* pair = REDUCT_HANDLE_TO_LIST(entry);

    return pair->length >= 2 ? pair : NULL;
}

static reduct_handle_t reduct_standard_alist_assoc(reduct_t* reduct, reduct_handle_t listHandle, reduct_handle_t key,
    reduct_handle_t val)
{
    reduct_string_t* internedKey = reduct_standard_alist_key(reduct, key);

    if (!REDUCT_HANDLE_IS_LIST(listHandle))
    {
        reduct_list_t* pair = reduct_list_new(reduct, 2);
        pair->handles[0] = key;
        pair->handles[1] = val;
        reduct_list_t* newList = reduct_list_new(reduct, 1);
        newList->handles[0] = REDUCT_HANDLE_FROM_LIST(pair);
        return REDUCT_HANDLE_FROM_LIST(newList);
    }

    reduct_list_t* list = REDUCT_HANDLE_TO_LIST(listHandle);

    for (uint32_t i = 0; i < list->length; i++)
    {
        if (!REDUCT_HANDLE_IS_LIST(list->handles[i]))
        {
            continue;
        }
        reduct_list_t* pair = REDUCT_HANDLE_TO_LIST(list->handles[i]);
        if (pair->length < 1 || !REDUCT_HANDLE_IS_STRING(pair->handles[0]))
        {
            continue;
        }

        if (reduct_string_ensure_interned(reduct, REDUCT_HANDLE_TO_STRING(pair->handles[0])) == internedKey)
        {
            if (pair->length >= 2 && pair->handles[1]._value == val._value)
            {
                return listHandle;
            }

            reduct_list_t* newList = reduct_list_new_handles(reduct, list->length, list->handles);
            reduct_list_t* newPair = reduct_list_new(reduct, 2);
            newPair->handles[0] = key;
            newPair->handles[1] = val;
            newList->handles[i] = REDUCT_HANDLE_FROM_LIST(newPair);
            return REDUCT_HANDLE_FROM_LIST(newList);
        }
    }

    reduct_list_t* newPair = reduct_list_new(reduct, 2);
    newPair->handles[0] = key;
    newPair->handles[1] = val;
    return REDUCT_HANDLE_FROM_LIST(reduct_list_append(reduct, list, REDUCT_HANDLE_FROM_LIST(newPair)));
}

reduct_handle_t reduct_standard_get_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 2, 3, "get-in");

    reduct_handle_t list = argv[0];
    reduct_handle_t path = argv[1];
    reduct_handle_t defaultVal = argc == 3 ? argv[2] : REDUCT_HANDLE_NONE();
    reduct_handle_t current = list;

    if (REDUCT_LIKELY(!REDUCT_HANDLE_IS_LIST(path)))
    {
        if (REDUCT_UNLIKELY(!REDUCT_HANDLE_IS_LIST(current)))
        {
            return defaultVal;
        }

        reduct_list_t* pair = reduct_standard_find_pair(reduct, REDUCT_HANDLE_TO_LIST(current), path);
        if (REDUCT_UNLIKELY(pair == NULL))
        {
            return defaultVal;
        }

        return pair->handles[1];
    }

    reduct_list_t* pathList = REDUCT_HANDLE_TO_LIST(path);
    for (size_t i = 0; i < pathList->length; i++)
    {
        if (REDUCT_UNLIKELY(!REDUCT_HANDLE_IS_LIST(current)))
        {
            return defaultVal;
        }

        reduct_list_t* pair = reduct_standard_find_pair(reduct, REDUCT_HANDLE_TO_LIST(current), pathList->handles[i]);
        if (REDUCT_UNLIKELY(pair == NULL))
        {
            return defaultVal;
        }

        current = pair->handles[1];
    }

    return current;
}

reduct_handle_t reduct_standard_assoc_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "assoc-in");

    reduct_handle_t list = argv[0];
    reduct_handle_t path = argv[1];

    reduct_handle_t val = argv[2];

    if (REDUCT_HANDLE_IS_NONE(path))
    {
        return val;
    }

    reduct_handle_t key;
    reduct_handle_t rest;

    if (REDUCT_HANDLE_IS_LIST(path))
    {
        reduct_list_t* p = REDUCT_HANDLE_TO_LIST(path);
        if (p->length == 0)
        {
            return val;
        }
        key = p->handles[0];
        rest = (p->length > 1) ? REDUCT_HANDLE_FROM_LIST(reduct_list_slice(reduct, p, 1, p->length))
                               : REDUCT_HANDLE_NONE();
    }
    else
    {
        key = path;
        rest = REDUCT_HANDLE_NONE();
    }

    reduct_handle_t sub = REDUCT_HANDLE_NONE();
    if (REDUCT_HANDLE_IS_LIST(list))
    {
        reduct_list_t* pair = reduct_standard_find_pair(reduct, REDUCT_HANDLE_TO_LIST(list), key);
        if (pair != NULL)
        {
            sub = pair->handles[1];
        }
    }

    reduct_handle_t assocInArgs[3] = {sub, rest, val};
    reduct_handle_t newVal = reduct_standard_assoc_in(reduct, 3, assocInArgs);
    return reduct_standard_alist_assoc(reduct, list, key, newVal);
}

reduct_handle_t reduct_standard_dissoc_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "dissoc-in");

    reduct_handle_t list = argv[0];

    reduct_handle_t path = argv[1];

    if (REDUCT_HANDLE_IS_NONE(path) || !REDUCT_HANDLE_IS_LIST(list))
    {
        return list;
    }

    reduct_handle_t key;
    reduct_handle_t rest;

    if (REDUCT_HANDLE_IS_LIST(path))
    {
        reduct_list_t* p = REDUCT_HANDLE_TO_LIST(path);
        if (p->length == 0)
        {
            return list;
        }
        key = p->handles[0];
        rest = (p->length > 1) ? REDUCT_HANDLE_FROM_LIST(reduct_list_slice(reduct, p, 1, p->length))
                               : REDUCT_HANDLE_NONE();
    }
    else
    {
        key = path;
        rest = REDUCT_HANDLE_NONE();
    }

    reduct_list_t* l = REDUCT_HANDLE_TO_LIST(list);

    if (REDUCT_HANDLE_IS_NONE(rest))
    {
        reduct_string_t* internedKey = reduct_standard_alist_key(reduct, key);
        for (uint32_t i = 0; i < l->length; i++)
        {
            if (!REDUCT_HANDLE_IS_LIST(l->handles[i]))
            {
                continue;
            }
            reduct_list_t* pair = REDUCT_HANDLE_TO_LIST(l->handles[i]);
            if (pair->length < 1 || !REDUCT_HANDLE_IS_STRING(pair->handles[0]))
            {
                continue;
            }

            if (reduct_string_ensure_interned(reduct, REDUCT_HANDLE_TO_STRING(pair->handles[0])) == internedKey)
            {
                reduct_list_t* newList = reduct_list_new(reduct, l->length - 1);
                if (i > 0)
                {
                    memcpy(newList->handles, l->handles, i * sizeof(reduct_handle_t));
                }
                if (i + 1 < l->length)
                {
                    memcpy(newList->handles + i, l->handles + i + 1, (l->length - i - 1) * sizeof(reduct_handle_t));
                }
                return REDUCT_HANDLE_FROM_LIST(newList);
            }
        }
        return list;
    }
    else
    {
        reduct_list_t* pair = reduct_standard_find_pair(reduct, l, key);
        if (pair == NULL)
        {
            return list;
        }

        reduct_handle_t dissocInArgs[2] = {pair->handles[1], rest};
        reduct_handle_t newVal = reduct_standard_dissoc_in(reduct, 2, dissocInArgs);
        if (newVal._value == pair->handles[1]._value)
        {
            return list;
        }
        return reduct_standard_alist_assoc(reduct, list, key, newVal);
    }
}

reduct_handle_t reduct_standard_update_in(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "update-in");

    reduct_handle_t list = argv[0];
    reduct_handle_t path = argv[1];
    reduct_handle_t callable = argv[2];

    reduct_handle_t getInArgs[2] = {list, path};
    reduct_handle_t currentVal = reduct_standard_get_in(reduct, 2, getInArgs);
    reduct_handle_t newVal = reduct_eval_call(reduct, callable, 1, &currentVal);
    reduct_handle_t assocInArgs[3] = {list, path, newVal};
    return reduct_standard_assoc_in(reduct, 3, assocInArgs);
}

static inline reduct_handle_t reduct_standard_list_project(reduct_t* reduct, reduct_handle_t list, size_t index,
    const char* name)
{
    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(list), "%s: expected list, got %s", name,
        REDUCT_HANDLE_GET_TYPE_STRING(list));

    reduct_list_t* src = REDUCT_HANDLE_TO_LIST(list);
    REDUCT_SCRATCH_GET(reduct, buf, reduct_handle_t, src->length);
    size_t count = 0;

    for (size_t i = 0; i < src->length; i++)
    {
        reduct_handle_t entry = src->handles[i];
        if (REDUCT_HANDLE_IS_LIST(entry))
        {
            reduct_list_t* entryList = REDUCT_HANDLE_TO_LIST(entry);
            if (entryList->length > index)
            {
                buf[count++] = entryList->handles[index];
            }
        }
    }

    reduct_list_t* resultList = reduct_list_new_handles(reduct, count, buf);
    REDUCT_SCRATCH_PUT(reduct, buf);
    return REDUCT_HANDLE_FROM_LIST(resultList);
}

reduct_handle_t reduct_standard_keys(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "keys");

    reduct_handle_t listHandle = argv[0];

    return reduct_standard_list_project(reduct, listHandle, 0, "keys");
}

static reduct_handle_t reduct_standard_values(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "values");

    reduct_handle_t listHandle = argv[0];

    return reduct_standard_list_project(reduct, listHandle, 1, "values");
}

reduct_handle_t reduct_standard_merge(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "merge");
    return reduct_list_merge(reduct, argc, argv);
}

static reduct_handle_t reduct_standard_explode(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "explode");
    assert(reduct != NULL);
    assert(argv != NULL || argc == 0);

    size_t totalCount = 0;
    for (size_t i = 0; i < argc; i++)
    {
        totalCount += reduct_handle_len(reduct, argv[i]);
    }

    reduct_list_t* list = reduct_list_new(reduct, totalCount);
    size_t offset = 0;
    for (size_t i = 0; i < argc; i++)
    {
        const char* str;
        size_t len;
        reduct_handle_string_data(reduct, argv[i], &str, &len);
        for (size_t j = 0; j < len; j++)
        {
            list->handles[offset++] = REDUCT_HANDLE_FROM_NUMBER((double)(int64_t)(unsigned char)str[j]);
        }
    }

    return REDUCT_HANDLE_FROM_LIST(list);
}

static reduct_handle_t reduct_standard_implode(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "implode");
    assert(reduct != NULL);
    assert(argv != NULL || argc == 0);

    size_t totalLen = 0;
    for (size_t i = 0; i < argc; i++)
    {
        if (!REDUCT_HANDLE_IS_LIST(argv[i]))
        {
            continue;
        }
        totalLen += REDUCT_HANDLE_TO_LIST(argv[i])->length;
    }

    reduct_string_t* result = reduct_string_new_quoted(reduct, totalLen);
    char* dest = result->chars;

    for (size_t i = 0; i < argc; i++)
    {
        if (!REDUCT_HANDLE_IS_LIST(argv[i]))
        {
            continue;
        }

        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(argv[i]);
        for (size_t j = 0; j < list->length; j++)
        {
            *dest++ = (char)(uint8_t)(int64_t)reduct_handle_require_number(reduct, list->handles[j]);
        }
    }

    return REDUCT_HANDLE_FROM_STRING(result);
}

static reduct_handle_t reduct_standard_repeat(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "repeat");

    reduct_handle_t handle = argv[0];

    reduct_handle_t count = argv[1];

    int64_t n = (int64_t)reduct_handle_require_number(reduct, count);
    REDUCT_ERROR_ASSERT(reduct, n >= 0, "repeat: count must be non-negative, got %lld", n);

    size_t len = (size_t)n;
    reduct_list_t* newList = reduct_list_new(reduct, len);
    for (size_t i = 0; i < len; i++)
    {
        newList->handles[i] = handle;
    }

    return REDUCT_HANDLE_FROM_LIST(newList);
}

static inline reduct_handle_t reduct_standard_sequence_check_edge(reduct_t* reduct, reduct_handle_t handle,
    reduct_handle_t target, bool start, const char* name)
{
    assert(reduct != NULL);

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(handle) || REDUCT_HANDLE_IS_STRING(handle),
        "%s: expected list or string, got %s", name, REDUCT_HANDLE_GET_TYPE_STRING(handle));

    if (REDUCT_HANDLE_IS_LIST(handle))
    {
        reduct_list_t* list = REDUCT_HANDLE_TO_LIST(handle);
        if (list->length == 0)
        {
            return REDUCT_HANDLE_FALSE();
        }
        size_t index = start ? 0 : list->length - 1;
        reduct_handle_t edge = list->handles[index];
        return REDUCT_HANDLE_FROM_BOOL(reduct_handle_compare(reduct, edge, target) == 0);
    }

    const char *srcStr, *tgtStr;
    size_t srcLen, tgtLen;
    reduct_handle_string_data(reduct, handle, &srcStr, &srcLen);
    reduct_handle_string_data(reduct, target, &tgtStr, &tgtLen);

    if (tgtLen > srcLen)
    {
        return REDUCT_HANDLE_FALSE();
    }
    const char* offset = start ? srcStr : srcStr + srcLen - tgtLen;
    return REDUCT_HANDLE_FROM_BOOL(memcmp(offset, tgtStr, tgtLen) == 0);
}

static reduct_handle_t reduct_standard_starts_with(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "starts-with?");

    reduct_handle_t handle = argv[0];
    reduct_handle_t prefix = argv[1];

    return reduct_standard_sequence_check_edge(reduct, handle, prefix, true, "starts-with?");
}

static reduct_handle_t reduct_standard_ends_with(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "ends-with?");

    reduct_handle_t handle = argv[0];
    reduct_handle_t suffix = argv[1];

    return reduct_standard_sequence_check_edge(reduct, handle, suffix, false, "ends-with?");
}

static reduct_handle_t reduct_standard_join(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "join");

    reduct_handle_t listHandle = argv[0];

    reduct_handle_t sepHandle = argv[1];

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(listHandle), "join: first argument must be a list, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(listHandle));

    reduct_list_t* list = REDUCT_HANDLE_TO_LIST(listHandle);
    if (list->length == 0)
    {
        return REDUCT_HANDLE_FROM_STRING(reduct_string_new_quoted(reduct, 0));
    }

    const char* sepStr;
    size_t sepLen;
    reduct_handle_string_data(reduct, sepHandle, &sepStr, &sepLen);

    size_t totalLen = 0;
    for (size_t i = 0; i < list->length; i++)
    {
        totalLen += reduct_handle_len(reduct, list->handles[i]);
        if (i + 1 < list->length)
        {
            totalLen += sepLen;
        }
    }

    reduct_string_t* result = reduct_string_new_quoted(reduct, totalLen);
    char* dst = result->chars;

    for (size_t i = 0; i < list->length; i++)
    {
        const char* srcStr;
        size_t srcLen;
        reduct_handle_string_data(reduct, list->handles[i], &srcStr, &srcLen);

        if (srcLen > 0)
        {
            memcpy(dst, srcStr, srcLen);
            dst += srcLen;
        }

        if (i + 1 < list->length && sepLen > 0)
        {
            memcpy(dst, sepStr, sepLen);
            dst += sepLen;
        }
    }

    return REDUCT_HANDLE_FROM_STRING(result);
}

static reduct_handle_t reduct_standard_split(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "split");

    reduct_handle_t srcHandle = argv[0];

    reduct_handle_t sepHandle = argv[1];

    const char *srcStr, *sepStr;
    size_t srcLen, sepLen;

    reduct_handle_string_data(reduct, srcHandle, &srcStr, &srcLen);
    reduct_handle_string_data(reduct, sepHandle, &sepStr, &sepLen);

    if (sepLen == 0)
    {
        reduct_list_t* resultList = reduct_list_new(reduct, srcLen);
        for (size_t i = 0; i < srcLen; i++)
        {
            resultList->handles[i] =
                REDUCT_HANDLE_FROM_STRING(reduct_string_substr(reduct, REDUCT_HANDLE_TO_STRING(srcHandle), i, 1));
        }

        return REDUCT_HANDLE_FROM_LIST(resultList);
    }

    if (sepLen > srcLen)
    {
        reduct_list_t* resultList = reduct_list_new(reduct, 1);
        resultList->handles[0] =
            REDUCT_HANDLE_FROM_STRING(reduct_string_substr(reduct, REDUCT_HANDLE_TO_STRING(srcHandle), 0, srcLen));

        return REDUCT_HANDLE_FROM_LIST(resultList);
    }

    REDUCT_SCRATCH_GET(reduct, parts, reduct_handle_t, 16);
    size_t count = 0;
    size_t capacity = 16;

    size_t lastPos = 0;
    for (size_t i = 0; i <= srcLen - sepLen; i++)
    {
        if (memcmp(srcStr + i, sepStr, sepLen) == 0)
        {
            if (count >= capacity)
            {
                capacity *= 2;
                REDUCT_SCRATCH_GROW(reduct, parts, reduct_handle_t, capacity);
            }
            parts[count++] = REDUCT_HANDLE_FROM_STRING(
                reduct_string_substr(reduct, REDUCT_HANDLE_TO_STRING(srcHandle), lastPos, i - lastPos));
            i += sepLen - 1;
            lastPos = i + 1;
        }
    }

    if (count >= capacity)
    {
        REDUCT_SCRATCH_GROW(reduct, parts, reduct_handle_t, count + 1);
    }
    parts[count++] = REDUCT_HANDLE_FROM_STRING(
        reduct_string_substr(reduct, REDUCT_HANDLE_TO_STRING(srcHandle), lastPos, srcLen - lastPos));

    reduct_list_t* resultList = reduct_list_new_handles(reduct, count, parts);
    REDUCT_SCRATCH_PUT(reduct, parts);

    return REDUCT_HANDLE_FROM_LIST(resultList);
}

static inline reduct_handle_t reduct_standard_string_transform(reduct_t* reduct, reduct_handle_t srcHandle, bool upper)
{
    const char* srcStr;
    size_t srcLen;
    reduct_handle_string_data(reduct, srcHandle, &srcStr, &srcLen);

    if (srcLen == 0)
    {
        return srcHandle;
    }

    reduct_string_t* result = reduct_string_new_quoted(reduct, srcLen);
    char* dst = result->chars;
    for (size_t i = 0; i < srcLen; i++)
    {
        dst[i] = upper ? REDUCT_CHAR_TO_UPPER(srcStr[i]) : REDUCT_CHAR_TO_LOWER(srcStr[i]);
    }

    return REDUCT_HANDLE_FROM_STRING(result);
}

static reduct_handle_t reduct_standard_upper(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "upper");

    reduct_handle_t srcHandle = argv[0];

    return reduct_standard_string_transform(reduct, srcHandle, true);
}

static reduct_handle_t reduct_standard_lower(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "lower");

    reduct_handle_t srcHandle = argv[0];

    return reduct_standard_string_transform(reduct, srcHandle, false);
}

static reduct_handle_t reduct_standard_trim(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "trim");

    reduct_handle_t srcHandle = argv[0];

    const char* srcStr;
    size_t srcLen;
    reduct_handle_string_data(reduct, srcHandle, &srcStr, &srcLen);

    if (srcLen == 0)
    {
        return srcHandle;
    }

    size_t start = 0;
    while (start < srcLen && REDUCT_CHAR_IS_WHITESPACE(srcStr[start]))
    {
        start++;
    }

    if (start == srcLen)
    {
        return REDUCT_HANDLE_FROM_STRING(reduct_string_new_quoted(reduct, 0));
    }

    size_t end = srcLen - 1;
    while (end > start && REDUCT_CHAR_IS_WHITESPACE(srcStr[end]))
    {
        end--;
    }

    return REDUCT_HANDLE_FROM_STRING(
        reduct_string_substr(reduct, REDUCT_HANDLE_TO_STRING(srcHandle), start, end - start + 1));
}

#define REDUCT_INTROSPECTION_LOOP(_predicate) \
    do \
    { \
        assert(reduct != NULL); \
        assert(argv != NULL || argc == 0); \
        for (size_t i = 0; i < argc; i++) \
        { \
            if (!(_predicate)) \
            { \
                return REDUCT_HANDLE_FALSE(); \
            } \
        } \
        return REDUCT_HANDLE_TRUE(); \
    } while (0)

#define REDUCT_INTROSPECTION_IMPL(_label, _name, _predicate_macro) \
    static reduct_handle_t _name(reduct_t* reduct, size_t argc, reduct_handle_t* argv) \
    { \
        REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, _label); \
        REDUCT_UNUSED(reduct); \
        REDUCT_INTROSPECTION_LOOP(_predicate_macro(argv[i])); \
    }

REDUCT_INTROSPECTION_IMPL("string?", reduct_standard_is_string, REDUCT_HANDLE_IS_STRING)
REDUCT_INTROSPECTION_IMPL("number?", reduct_standard_is_number, REDUCT_HANDLE_IS_NUMBER)
REDUCT_INTROSPECTION_IMPL("lambda?", reduct_standard_is_lambda, REDUCT_HANDLE_IS_LAMBDA)
REDUCT_INTROSPECTION_IMPL("list?", reduct_standard_is_list, REDUCT_HANDLE_IS_LIST)

static reduct_handle_t reduct_standard_is_native(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "native?");
    REDUCT_INTROSPECTION_LOOP(REDUCT_HANDLE_IS_NATIVE(argv[i]));
}

static reduct_handle_t reduct_standard_is_callable(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "callable?");
    REDUCT_INTROSPECTION_LOOP(REDUCT_HANDLE_IS_CALLABLE(argv[i]));
}

static inline bool reduct_standard_sequence_is_empty(reduct_t* reduct, reduct_handle_t handle)
{
    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_LIST(handle) || REDUCT_HANDLE_IS_STRING(handle),
        "empty?: expected list or string, got %s", REDUCT_HANDLE_GET_TYPE_STRING(handle));

    return REDUCT_HANDLE_IS_EMPTY(handle);
}

static reduct_handle_t reduct_standard_is_empty(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "empty?");
    REDUCT_INTROSPECTION_LOOP(reduct_standard_sequence_is_empty(reduct, argv[i]));
}

REDUCT_INTROSPECTION_IMPL("true?", reduct_standard_is_true, REDUCT_HANDLE_IS_TRUE)
REDUCT_INTROSPECTION_IMPL("false?", reduct_standard_is_false, REDUCT_HANDLE_IS_FALSE)
REDUCT_INTROSPECTION_IMPL("none?", reduct_standard_is_none, REDUCT_HANDLE_IS_NONE)

static reduct_handle_t reduct_standard_run(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "run");

    reduct_handle_t handle = argv[0];

    const char* str;
    size_t len;
    reduct_handle_string_data(reduct, handle, &str, &len);

    reduct_handle_t ast = reduct_parse(reduct, str, len, "<run>");
    return reduct_eval(reduct, ast);
}

static void reduct_standard_io_string(reduct_t* reduct, reduct_handle_t handle, const char** str, size_t* len)
{
    REDUCT_ERROR_ASSERT_AT(reduct, handle, REDUCT_HANDLE_IS_STRING(handle), "expected a string, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(handle));

    reduct_handle_string_data(reduct, handle, str, len);
}

static void reduct_standard_io_path(reduct_t* reduct, reduct_handle_t handle, const char** str, size_t* len)
{
    REDUCT_ERROR_ASSERT_AT(reduct, handle, REDUCT_HANDLE_IS_STRING(handle), "expected a path, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(handle));

    reduct_handle_string_data(reduct, handle, str, len);
}

static reduct_io_descriptor_t reduct_standard_io_descriptor(reduct_t* reduct, reduct_handle_t handle)
{
    REDUCT_ERROR_ASSERT_AT(reduct, handle, REDUCT_HANDLE_IS_NUMBER(handle), "expected a descriptor, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(handle));

    const double number = REDUCT_HANDLE_TO_NUMBER(handle);
    REDUCT_ERROR_ASSERT_AT(reduct, handle, number >= 0.0 && number < 4294967296.0 && number == floor(number),
        "expected a descriptor, got %g", number);

    return (reduct_io_descriptor_t)number;
}

static uint64_t reduct_standard_io_integer(reduct_t* reduct, reduct_handle_t handle, const char* what)
{
    REDUCT_ERROR_ASSERT_AT(reduct, handle, REDUCT_HANDLE_IS_NUMBER(handle), "%s: expected a number, got %s", what,
        REDUCT_HANDLE_GET_TYPE_STRING(handle));

    const double number = REDUCT_HANDLE_TO_NUMBER(handle);
    REDUCT_ERROR_ASSERT_AT(reduct, handle, number >= 0.0 && number < 18446744073709551616.0 && number == floor(number),
        "%s: expected a non-negative integer, got %g", what, number);

    return (uint64_t)number;
}

static reduct_io_mode_t reduct_standard_io_mode(reduct_t* reduct, reduct_handle_t handle, const char* str, size_t len)
{
    if (len == 1)
    {
        switch (str[0])
        {
        case 'r':
            return REDUCT_IO_MODE_READ;
        case 'w':
            return REDUCT_IO_MODE_WRITE;
        case 'a':
            return REDUCT_IO_MODE_APPEND;
        default:
            break;
        }
    }
    else if (len == 2 && str[1] == '+')
    {
        switch (str[0])
        {
        case 'r':
            return REDUCT_IO_MODE_READ_UPDATE;
        case 'w':
            return REDUCT_IO_MODE_WRITE_UPDATE;
        case 'a':
            return REDUCT_IO_MODE_APPEND_UPDATE;
        default:
            break;
        }
    }

    REDUCT_ERROR_THROW_AT(reduct, handle, "expected one of \"r\", \"w\", \"a\", \"r+\", \"w+\" or \"a+\", got '%.*s'",
        (int)len, str);
}

static void reduct_standard_io_print_value(reduct_t* reduct, reduct_handle_t value)
{
    if (REDUCT_HANDLE_IS_NUMBER(value))
    {
        char text[REDUCT_NUMBER_MAX_LENGTH + 1];
        reduct_number_format(text, sizeof(text), REDUCT_HANDLE_TO_NUMBER(value));
        reduct_io_write(reduct, REDUCT_IO_DESCRIPTOR_STDOUT, text, strlen(text));
    }
    else if (REDUCT_HANDLE_IS_STRING(value) && (REDUCT_HANDLE_TO_STRING(value)->flags & REDUCT_STRING_FLAG_QUOTED))
    {
        const char* str;
        size_t len;
        reduct_handle_string_data(reduct, value, &str, &len);
        reduct_io_write(reduct, REDUCT_IO_DESCRIPTOR_STDOUT, str, len);
    }
    else
    {
        const size_t len = reduct_stringify(reduct, value, NULL, 0);
        REDUCT_SCRATCH_GET(reduct, buffer, char, len + 1);
        reduct_stringify(reduct, value, buffer, len + 1);

        // Writing can fail, and the scratch buffer has to be returned whether or not it does.
        reduct_error_t error = REDUCT_ERROR();
        REDUCT_ERROR_TRY(reduct, &error)
        {
            reduct_io_write(reduct, REDUCT_IO_DESCRIPTOR_STDOUT, buffer, len);
        }

        REDUCT_SCRATCH_PUT(reduct, buffer);

        if (!REDUCT_ERROR_SUCCESS(&error))
        {
            reduct_error_push(reduct, &error);
        }
    }
}

static void reduct_standard_io_write_path(reduct_t* reduct, const char* path, size_t pathLength, reduct_io_mode_t mode,
    const char* content, size_t contentLength)
{
    const reduct_io_descriptor_t stream = reduct_io_open(reduct, path, pathLength, mode);

    reduct_error_t error = REDUCT_ERROR();
    REDUCT_ERROR_TRY(reduct, &error)
    {
        reduct_io_write(reduct, stream, content, contentLength);
    }

    if (REDUCT_ERROR_SUCCESS(&error))
    {
        reduct_io_close(reduct, stream);
        return;
    }

    reduct_error_t closed = REDUCT_ERROR();
    REDUCT_ERROR_TRY(reduct, &closed)
    {
        reduct_io_close(reduct, stream);
    }

    reduct_error_push(reduct, &error);
}

static reduct_handle_t reduct_standard_stdin(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 0, "stdin");

    (void)reduct;

    return REDUCT_HANDLE_FROM_NUMBER((double)REDUCT_IO_DESCRIPTOR_STDIN);
}

static reduct_handle_t reduct_standard_stdout(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 0, "stdout");

    (void)reduct;

    return REDUCT_HANDLE_FROM_NUMBER((double)REDUCT_IO_DESCRIPTOR_STDOUT);
}

static reduct_handle_t reduct_standard_stderr(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 0, "stderr");

    (void)reduct;

    return REDUCT_HANDLE_FROM_NUMBER((double)REDUCT_IO_DESCRIPTOR_STDERR);
}

static reduct_handle_t reduct_standard_open(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "open!");

    reduct_handle_t state = argv[0];
    reduct_handle_t path = argv[1];
    reduct_handle_t mode = argv[2];

    (void)state;

    const char* pathStr;
    size_t pathLen;
    reduct_standard_io_path(reduct, path, &pathStr, &pathLen);

    const char* modeStr;
    size_t modeLen;
    reduct_standard_io_string(reduct, mode, &modeStr, &modeLen);

    const reduct_io_descriptor_t stream =
        reduct_io_open(reduct, pathStr, pathLen, reduct_standard_io_mode(reduct, mode, modeStr, modeLen));

    return REDUCT_HANDLE_FROM_NUMBER((double)stream);
}

static reduct_handle_t reduct_standard_close(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "close!");

    reduct_handle_t state = argv[0];

    reduct_handle_t stream = argv[1];

    reduct_io_close(reduct, reduct_standard_io_descriptor(reduct, stream));
    return state;
}

static reduct_handle_t reduct_standard_read(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "read!");

    reduct_handle_t state = argv[0];
    reduct_handle_t stream = argv[1];
    reduct_handle_t count = argv[2];

    (void)state;

    const reduct_io_descriptor_t descriptor = reduct_standard_io_descriptor(reduct, stream);
    const uint64_t requested = reduct_standard_io_integer(reduct, count, "read");

    if (requested > REDUCT_IO_MAX_SIZE)
    {
        REDUCT_ERROR_THROW_AT(reduct, count, "read: cannot read more than %u bytes at a time",
            (unsigned int)REDUCT_IO_MAX_SIZE);
    }

    if (requested == 0)
    {
        return REDUCT_HANDLE_FROM_STRING(reduct_string_new_quoted(reduct, 0));
    }

    size_t length = 0;
    char* buffer = reduct_io_read_all(reduct, descriptor, 0, (size_t)requested, &length);

    if (length == 0)
    {
        free(buffer);
        return REDUCT_HANDLE_NONE();
    }

    reduct_string_t* string = reduct_string_new_buffer_quoted(reduct, buffer, length);
    free(buffer);
    return REDUCT_HANDLE_FROM_STRING(string);
}

static reduct_handle_t reduct_standard_read_line(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "read-line!");

    reduct_handle_t state = argv[0];
    reduct_handle_t stream = argv[1];

    (void)state;

    size_t length = 0;
    char* line = reduct_io_read_line(reduct, reduct_standard_io_descriptor(reduct, stream), &length);

    if (line == NULL)
    {
        return REDUCT_HANDLE_NONE();
    }

    reduct_string_t* string = reduct_string_new_buffer_quoted(reduct, line, length);
    free(line);
    return REDUCT_HANDLE_FROM_STRING(string);
}

static reduct_handle_t reduct_standard_read_lines(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "read-lines!");

    reduct_handle_t state = argv[0];
    reduct_handle_t stream = argv[1];

    (void)state;

    const reduct_io_descriptor_t descriptor = reduct_standard_io_descriptor(reduct, stream);

    size_t count = 0;
    size_t capacity = 8;
    reduct_handle_t* lines = malloc(capacity * sizeof(*lines));
    if (lines == NULL)
    {
        REDUCT_ERROR_THROW(reduct, "out of memory");
    }

    while (true)
    {
        size_t length = 0;
        char* line = reduct_io_read_line(reduct, descriptor, &length);
        if (line == NULL)
        {
            break;
        }

        if (count == capacity)
        {
            capacity *= 2;
            reduct_handle_t* resized = realloc(lines, capacity * sizeof(*resized));
            if (resized == NULL)
            {
                free(line);
                free(lines);
                REDUCT_ERROR_THROW(reduct, "out of memory");
            }

            lines = resized;
        }

        lines[count++] = REDUCT_HANDLE_FROM_STRING(reduct_string_new_buffer_quoted(reduct, line, length));
        free(line);
    }

    reduct_list_t* list = reduct_list_new_handles(reduct, count, lines);
    free(lines);
    return REDUCT_HANDLE_FROM_LIST(list);
}

static reduct_handle_t reduct_standard_read_all(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "read-all!");

    reduct_handle_t state = argv[0];
    reduct_handle_t stream = argv[1];

    (void)state;

    size_t length = 0;
    char* buffer =
        reduct_io_read_all(reduct, reduct_standard_io_descriptor(reduct, stream), 0, REDUCT_IO_MAX_SIZE, &length);

    reduct_string_t* string = reduct_string_new_buffer_quoted(reduct, buffer, length);
    free(buffer);
    return REDUCT_HANDLE_FROM_STRING(string);
}

static reduct_handle_t reduct_standard_write(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "write!");

    reduct_handle_t state = argv[0];
    reduct_handle_t stream = argv[1];

    reduct_handle_t content = argv[2];

    const reduct_io_descriptor_t descriptor = reduct_standard_io_descriptor(reduct, stream);

    const char* str;
    size_t len;
    reduct_standard_io_string(reduct, content, &str, &len);

    reduct_io_write(reduct, descriptor, str, len);
    return state;
}

static reduct_handle_t reduct_standard_write_line(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "write-line!");

    reduct_handle_t state = argv[0];
    reduct_handle_t stream = argv[1];

    reduct_handle_t content = argv[2];

    const reduct_io_descriptor_t descriptor = reduct_standard_io_descriptor(reduct, stream);

    const char* str;
    size_t len;
    reduct_standard_io_string(reduct, content, &str, &len);

    reduct_io_write(reduct, descriptor, str, len);
    reduct_io_write(reduct, descriptor, "\n", 1);
    return state;
}

static reduct_handle_t reduct_standard_flush(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "flush!");

    reduct_handle_t state = argv[0];

    reduct_handle_t stream = argv[1];

    reduct_io_flush(reduct, reduct_standard_io_descriptor(reduct, stream));
    return state;
}

static reduct_handle_t reduct_standard_seek(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "seek!");

    reduct_handle_t state = argv[0];
    reduct_handle_t stream = argv[1];
    reduct_handle_t offset = argv[2];

    (void)state;

    const reduct_io_descriptor_t descriptor = reduct_standard_io_descriptor(reduct, stream);
    const uint64_t position = reduct_standard_io_integer(reduct, offset, "seek");

    return REDUCT_HANDLE_FROM_NUMBER((double)reduct_io_seek(reduct, descriptor, position));
}

static reduct_handle_t reduct_standard_tell(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "tell!");

    reduct_handle_t state = argv[0];
    reduct_handle_t stream = argv[1];

    (void)state;

    return REDUCT_HANDLE_FROM_NUMBER((double)reduct_io_tell(reduct, reduct_standard_io_descriptor(reduct, stream)));
}

static reduct_handle_t reduct_standard_read_file(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "read-file!");

    reduct_handle_t state = argv[0];
    reduct_handle_t path = argv[1];

    (void)state;

    const char* pathStr;
    size_t pathLen;
    reduct_standard_io_path(reduct, path, &pathStr, &pathLen);

    reduct_io_metadata_t metadata;
    if (!reduct_io_metadata(reduct, pathStr, pathLen, &metadata))
    {
        REDUCT_ERROR_THROW_AT(reduct, path, "could not open '%.*s': no such file or directory", (int)pathLen, pathStr);
    }

    if (metadata.size > REDUCT_IO_MAX_SIZE)
    {
        REDUCT_ERROR_THROW_AT(reduct, path, "'%.*s' is too large to read", (int)pathLen, pathStr);
    }

    const reduct_io_descriptor_t stream = reduct_io_open(reduct, pathStr, pathLen, REDUCT_IO_MODE_READ);

    reduct_string_t* string = NULL;
    reduct_error_t error = REDUCT_ERROR();
    REDUCT_ERROR_TRY(reduct, &error)
    {
        if (metadata.kind == REDUCT_IO_KIND_FILE && metadata.size > 0)
        {
            string = reduct_string_new_quoted(reduct, (size_t)metadata.size);
            const size_t read = reduct_io_read_exact(reduct, stream, string->chars, (size_t)metadata.size);

            if (read < (size_t)metadata.size)
            {
                string = reduct_string_new_buffer_quoted(reduct, string->chars, read);
            }
        }
        else
        {
            size_t length = 0;
            char* buffer = reduct_io_read_all(reduct, stream, (size_t)metadata.size, REDUCT_IO_MAX_SIZE, &length);
            string = reduct_string_new_buffer_quoted(reduct, buffer, length);
            free(buffer);
        }
    }

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        reduct_error_t closed = REDUCT_ERROR();
        REDUCT_ERROR_TRY(reduct, &closed)
        {
            reduct_io_close(reduct, stream);
        }

        reduct_error_push(reduct, &error);
        return REDUCT_HANDLE_NONE();
    }

    reduct_io_close(reduct, stream);
    return REDUCT_HANDLE_FROM_STRING(string);
}

static reduct_handle_t reduct_standard_write_file(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "write-file!");

    reduct_handle_t state = argv[0];
    reduct_handle_t path = argv[1];

    reduct_handle_t content = argv[2];

    const char* pathStr;
    size_t pathLen;
    reduct_standard_io_path(reduct, path, &pathStr, &pathLen);

    const char* contentStr;
    size_t contentLen;
    reduct_standard_io_string(reduct, content, &contentStr, &contentLen);

    reduct_standard_io_write_path(reduct, pathStr, pathLen, REDUCT_IO_MODE_WRITE, contentStr, contentLen);
    return state;
}

static reduct_handle_t reduct_standard_append_file(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "append-file!");

    reduct_handle_t state = argv[0];
    reduct_handle_t path = argv[1];

    reduct_handle_t content = argv[2];

    const char* pathStr;
    size_t pathLen;
    reduct_standard_io_path(reduct, path, &pathStr, &pathLen);

    const char* contentStr;
    size_t contentLen;
    reduct_standard_io_string(reduct, content, &contentStr, &contentLen);

    reduct_standard_io_write_path(reduct, pathStr, pathLen, REDUCT_IO_MODE_APPEND, contentStr, contentLen);
    return state;
}

static reduct_handle_t reduct_standard_to_file(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "to-file!");

    reduct_handle_t content = argv[0];

    reduct_handle_t path = argv[1];

    const char* pathStr;
    size_t pathLen;
    reduct_standard_io_path(reduct, path, &pathStr, &pathLen);

    const char* contentStr;
    size_t contentLen;
    reduct_standard_io_string(reduct, content, &contentStr, &contentLen);

    reduct_standard_io_write_path(reduct, pathStr, pathLen, REDUCT_IO_MODE_WRITE, contentStr, contentLen);
    return content;
}

static reduct_handle_t reduct_standard_stat(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "stat!");

    reduct_handle_t state = argv[0];
    reduct_handle_t path = argv[1];

    (void)state;

    const char* pathStr;
    size_t pathLen;
    reduct_standard_io_path(reduct, path, &pathStr, &pathLen);

    reduct_io_metadata_t metadata;
    if (!reduct_io_metadata(reduct, pathStr, pathLen, &metadata))
    {
        return REDUCT_HANDLE_NONE();
    }

    const char* kind = metadata.kind == REDUCT_IO_KIND_DIRECTORY
        ? "directory"
        : (metadata.kind == REDUCT_IO_KIND_FILE ? "file" : "other");

    return REDUCT_HANDLE_FROM_LIST(reduct_list_new_alist(reduct, 3, "type",
        REDUCT_HANDLE_FROM_STRING(reduct_string_new_cstr(reduct, kind)), "size",
        REDUCT_HANDLE_FROM_NUMBER((double)metadata.size), "modified", REDUCT_HANDLE_FROM_NUMBER(metadata.modified)));
}

static reduct_handle_t reduct_standard_read_dir(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "read-dir!");

    reduct_handle_t state = argv[0];
    reduct_handle_t path = argv[1];

    (void)state;

    const char* pathStr;
    size_t pathLen;
    reduct_standard_io_path(reduct, path, &pathStr, &pathLen);

    char** names = NULL;
    size_t count = 0;

    if (!reduct_io_read_directory(reduct, pathStr, pathLen, &names, &count))
    {
        return REDUCT_HANDLE_NONE();
    }

    reduct_list_t* list = reduct_list_new(reduct, count);
    for (size_t i = 0; i < count; i++)
    {
        list->handles[i] = REDUCT_HANDLE_FROM_STRING(reduct_string_new_cstr(reduct, names[i]));
    }

    reduct_io_free_directory(names, count);
    return REDUCT_HANDLE_FROM_LIST(list);
}

static reduct_handle_t reduct_standard_remove(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "remove!");

    reduct_handle_t state = argv[0];

    reduct_handle_t path = argv[1];

    const char* pathStr;
    size_t pathLen;
    reduct_standard_io_path(reduct, path, &pathStr, &pathLen);

    reduct_io_remove(reduct, pathStr, pathLen);
    return state;
}

static reduct_handle_t reduct_standard_rename(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "rename!");

    reduct_handle_t state = argv[0];
    reduct_handle_t from = argv[1];

    reduct_handle_t to = argv[2];

    const char* fromStr;
    size_t fromLen;
    reduct_standard_io_path(reduct, from, &fromStr, &fromLen);

    const char* toStr;
    size_t toLen;
    reduct_standard_io_path(reduct, to, &toStr, &toLen);

    reduct_io_rename(reduct, fromStr, fromLen, toStr, toLen);
    return state;
}

static reduct_handle_t reduct_standard_mkdir(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "mkdir!");

    reduct_handle_t state = argv[0];

    reduct_handle_t path = argv[1];

    const char* pathStr;
    size_t pathLen;
    reduct_standard_io_path(reduct, path, &pathStr, &pathLen);

    reduct_io_create_directory(reduct, pathStr, pathLen);
    return state;
}

static reduct_handle_t reduct_standard_cwd(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "cwd!");

    reduct_handle_t state = argv[0];

    (void)state;

    char* path = reduct_io_get_working_directory(reduct);
    reduct_string_t* string = reduct_string_new_cstr(reduct, path);
    free(path);
    return REDUCT_HANDLE_FROM_STRING(string);
}

static reduct_handle_t reduct_standard_chdir(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "chdir!");

    reduct_handle_t state = argv[0];

    reduct_handle_t path = argv[1];

    const char* pathStr;
    size_t pathLen;
    reduct_standard_io_path(reduct, path, &pathStr, &pathLen);

    reduct_io_set_working_directory(reduct, pathStr, pathLen);
    return state;
}

static reduct_handle_t reduct_standard_print(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "print!");
    assert(reduct != NULL);
    REDUCT_ERROR_ASSERT(reduct, argc > 0, "print: expected at least 1 argument(s), got %zu", (size_t)argc);

    for (size_t i = 1; i < argc; i++)
    {
        if (i > 1)
        {
            reduct_io_write(reduct, REDUCT_IO_DESCRIPTOR_STDOUT, " ", 1);
        }

        reduct_standard_io_print_value(reduct, argv[i]);
    }

    return argv[0];
}

static reduct_handle_t reduct_standard_println(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "println!");
    assert(reduct != NULL);

    const reduct_handle_t state = reduct_standard_print(reduct, argc, argv);
    reduct_io_write(reduct, REDUCT_IO_DESCRIPTOR_STDOUT, "\n", 1);
    return state;
}

static reduct_handle_t reduct_standard_echo(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "echo!");
    assert(reduct != NULL);
    REDUCT_ERROR_ASSERT(reduct, argc > 0, "echo: expected at least 1 argument(s), got %zu", (size_t)argc);

    for (size_t i = 0; i < argc; i++)
    {
        if (i > 0)
        {
            reduct_io_write(reduct, REDUCT_IO_DESCRIPTOR_STDOUT, " ", 1);
        }

        reduct_standard_io_print_value(reduct, argv[i]);
    }

    reduct_io_write(reduct, REDUCT_IO_DESCRIPTOR_STDOUT, "\n", 1);
    return argv[0];
}

static reduct_handle_t reduct_standard_ord(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "ord");

    reduct_handle_t handle = argv[0];

    const char* str;
    size_t len;
    reduct_handle_string_data(reduct, handle, &str, &len);

    REDUCT_ERROR_ASSERT(reduct, len > 0, "ord: expected a non-empty string");

    return REDUCT_HANDLE_FROM_NUMBER((double)(int64_t)(uint8_t)str[0]);
}

static reduct_handle_t reduct_standard_chr(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "chr");

    reduct_handle_t handle = argv[0];

    int64_t val = (int64_t)reduct_handle_require_number(reduct, handle);
    REDUCT_ERROR_ASSERT(reduct, val >= 0 && val <= 255, "chr: expected integer 0-255, got %lld", (long long)val);

    char c = (char)(uint8_t)val;
    return REDUCT_HANDLE_FROM_STRING(reduct_string_new_buffer_quoted(reduct, &c, 1));
}

static void reduct_standard_format_append(reduct_t* reduct, char** buffer, size_t* length, const char* str, size_t len)
{
    REDUCT_SCRATCH_GROW(reduct, *buffer, char, *length + len);

    memcpy(*buffer + *length, str, len);
    *length += len;
}

static reduct_handle_t reduct_standard_format(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "format");
    assert(reduct != NULL);

    if (argc == 0)
    {
        return REDUCT_HANDLE_FROM_STRING(reduct_string_new_quoted(reduct, 0));
    }

    const char* fmtStr;
    size_t fmtLen;
    reduct_handle_string_data(reduct, argv[0], &fmtStr, &fmtLen);

    REDUCT_SCRATCH_GET(reduct, buffer, char, REDUCT_SCRATCH_INITIAL);
    size_t length = 0;
    size_t argIndex = 1;

    for (size_t i = 0; i < fmtLen; i++)
    {
        if (fmtStr[i] == '{' && i + 1 < fmtLen && fmtStr[i + 1] == '{')
        {
            reduct_standard_format_append(reduct, &buffer, &length, "{", 1);
            i++;
            continue;
        }

        if (fmtStr[i] == '}')
        {
            if (i + 1 >= fmtLen || fmtStr[i + 1] != '}')
            {
                REDUCT_ERROR_THROW(reduct, "format: unmatched '}'");
            }

            reduct_standard_format_append(reduct, &buffer, &length, "}", 1);
            i++;
            continue;
        }

        if (fmtStr[i] != '{')
        {
            reduct_standard_format_append(reduct, &buffer, &length, &fmtStr[i], 1);
            continue;
        }

        size_t j = i + 1;
        size_t explicitIndex = 0;
        bool hasExplicitIndex = false;

        while (j < fmtLen && fmtStr[j] >= '0' && fmtStr[j] <= '9')
        {
            size_t digit = (size_t)(fmtStr[j] - '0');

            explicitIndex = explicitIndex > (SIZE_MAX - digit) / 10 ? SIZE_MAX : explicitIndex * 10 + digit;

            hasExplicitIndex = true;
            j++;
        }

        if (j >= fmtLen || fmtStr[j] != '}')
        {
            REDUCT_ERROR_THROW(reduct, "format: invalid format specifier");
        }

        size_t index;

        if (hasExplicitIndex)
        {
            if (explicitIndex >= argc)
            {
                REDUCT_ERROR_THROW(reduct, "format: argument index out of range");
            }

            index = explicitIndex + 1;
        }
        else
        {
            index = argIndex++;
        }

        if (index >= argc)
        {
            REDUCT_ERROR_THROW(reduct, "format: argument index out of range");
        }

        if (REDUCT_HANDLE_IS_STRING(argv[index]))
        {
            const char* str;
            size_t len;
            reduct_handle_string_data(reduct, argv[index], &str, &len);
            reduct_standard_format_append(reduct, &buffer, &length, str, len);
        }
        else
        {
            size_t needed = reduct_stringify(reduct, argv[index], NULL, 0);

            REDUCT_SCRATCH_GROW(reduct, buffer, char, length + needed + 1);
            reduct_stringify(reduct, argv[index], buffer + length, needed + 1);
            length += needed;
        }

        i = j;
    }

    reduct_string_t* resultString = reduct_string_new_quoted(reduct, length);

    if (length > 0)
    {
        memcpy(resultString->chars, buffer, length);
    }

    REDUCT_SCRATCH_PUT(reduct, buffer);

    return REDUCT_HANDLE_FROM_STRING(resultString);
}

static reduct_handle_t reduct_standard_now(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 0, "now!");

    assert(reduct != NULL);
    REDUCT_UNUSED(reduct);

    struct timespec ts;
    timespec_get(&ts, TIME_UTC);

    return REDUCT_HANDLE_FROM_NUMBER((double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0);
}

static reduct_handle_t reduct_standard_uptime(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 0, "uptime!");

    assert(reduct != NULL);

    struct timespec now;
    timespec_get(&now, TIME_UTC);

    const struct timespec* start = &reduct->global->startTime;

    return REDUCT_HANDLE_FROM_NUMBER(
        (double)(now.tv_sec - start->tv_sec) * 1000.0 + (double)(now.tv_nsec - start->tv_nsec) / 1000000.0);
}

static reduct_handle_t reduct_standard_env(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 0, "env!");

    assert(reduct != NULL);

    extern char** environ;

    size_t count = 0;
    for (size_t i = 0; environ[i] != NULL; i++)
    {
        if (strchr(environ[i], '=') != NULL)
        {
            count++;
        }
    }

    reduct_list_t* list = reduct_list_new(reduct, count);
    size_t offset = 0;

    for (size_t i = 0; environ[i] != NULL; i++)
    {
        char* env = environ[i];
        char* eq = strchr(env, '=');
        if (eq == NULL)
        {
            continue;
        }

        reduct_list_t* pair = reduct_list_new(reduct, 2);
        pair->handles[0] = REDUCT_HANDLE_FROM_STRING(reduct_string_new_buffer_quoted(reduct, env, (size_t)(eq - env)));
        pair->handles[1] = REDUCT_HANDLE_FROM_STRING(reduct_string_new_buffer_quoted(reduct, eq + 1, strlen(eq + 1)));

        list->handles[offset++] = REDUCT_HANDLE_FROM_LIST(pair);
    }

    assert(offset == count);

    return REDUCT_HANDLE_FROM_LIST(list);
}

static reduct_handle_t reduct_standard_args(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 0, "args!");

    assert(reduct != NULL);

    const size_t count = reduct->global->argumentCount;
    if (count == 0)
    {
        return REDUCT_HANDLE_CREATE_LIST(reduct, 0);
    }

    reduct_list_t* list = reduct_list_new(reduct, count);
    for (size_t index = 0; index < count; ++index)
    {
        const char* argument = reduct->global->arguments[index];
        list->handles[index] =
            REDUCT_HANDLE_FROM_STRING(reduct_string_new_buffer_quoted(reduct, argument, strlen(argument)));
    }

    return REDUCT_HANDLE_FROM_LIST(list);
}

#define REDUCT_MATH_MIN_MAX_IMPL(_label, _name, _op) \
    static reduct_handle_t _name(reduct_t* reduct, size_t argc, reduct_handle_t* argv) \
    { \
        REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, _label); \
        reduct_handle_t current = argv[0]; \
        for (size_t i = 1; i < argc; i++) \
        { \
            double cv = reduct_handle_require_number(reduct, current); \
            double av = reduct_handle_require_number(reduct, argv[i]); \
            current = REDUCT_HANDLE_FROM_NUMBER(cv _op av ? cv : av); \
        } \
        return current; \
    }

REDUCT_MATH_MIN_MAX_IMPL("min", reduct_standard_min, <)
REDUCT_MATH_MIN_MAX_IMPL("max", reduct_standard_max, >)

static reduct_handle_t reduct_standard_clamp(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 3, "clamp");

    reduct_handle_t val = argv[0];
    reduct_handle_t minVal = argv[1];

    reduct_handle_t maxVal = argv[2];

    double cv = reduct_handle_require_number(reduct, val);
    double mn = reduct_handle_require_number(reduct, minVal);
    double mx = reduct_handle_require_number(reduct, maxVal);
    if (cv < mn)
    {
        cv = mn;
    }
    if (cv > mx)
    {
        cv = mx;
    }

    return REDUCT_HANDLE_FROM_NUMBER(cv);
}

#define REDUCT_MATH_UNARY_IMPL(_label, _name, _intFunc, _floatFunc) \
    static reduct_handle_t _name(reduct_t* reduct, size_t argc, reduct_handle_t* argv) \
    { \
        REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, _label); \
        double f = reduct_handle_require_number(reduct, argv[0]); \
        return REDUCT_HANDLE_FROM_NUMBER((double)_floatFunc(f)); \
    }

#define REDUCT_INT_ABS(_x) ((_x) < 0 ? -(_x) : (_x))
REDUCT_MATH_UNARY_IMPL("abs", reduct_standard_abs, REDUCT_INT_ABS, fabs)
REDUCT_MATH_UNARY_IMPL("exp", reduct_standard_exp, exp, exp)
REDUCT_MATH_UNARY_IMPL("sqrt", reduct_standard_sqrt, sqrt, sqrt)

#define REDUCT_MATH_UNARY_TO_INT_IMPL(_label, _name, _float_func) \
    static reduct_handle_t _name(reduct_t* reduct, size_t argc, reduct_handle_t* argv) \
    { \
        REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, _label); \
        double f = reduct_handle_require_number(reduct, argv[0]); \
        return REDUCT_HANDLE_FROM_NUMBER((double)(int64_t)_float_func(f)); \
    }

REDUCT_MATH_UNARY_TO_INT_IMPL("floor", reduct_standard_floor, floor)
REDUCT_MATH_UNARY_TO_INT_IMPL("ceil", reduct_standard_ceil, ceil)
REDUCT_MATH_UNARY_TO_INT_IMPL("round", reduct_standard_round, round)

static reduct_handle_t reduct_standard_pow(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "pow");

    reduct_handle_t base = argv[0];

    reduct_handle_t exp = argv[1];

    double bv = reduct_handle_require_number(reduct, base);
    double ev = reduct_handle_require_number(reduct, exp);
    return REDUCT_HANDLE_FROM_NUMBER(pow(bv, ev));
}

static reduct_handle_t reduct_standard_log(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 1, 2, "log");

    reduct_handle_t val = argv[0];

    reduct_handle_t base = argc == 2 ? argv[1] : REDUCT_HANDLE_NONE();

    double vv = reduct_handle_require_number(reduct, val);
    if (REDUCT_HANDLE_IS_NONE(base))
    {
        return REDUCT_HANDLE_FROM_NUMBER(log(vv));
    }

    double bv = reduct_handle_require_number(reduct, base);
    return REDUCT_HANDLE_FROM_NUMBER(log(vv) / log(bv));
}

#define REDUCT_MATH_UNARY_FLOAT_IMPL(_label, _name, _func) \
    static reduct_handle_t _name(reduct_t* reduct, size_t argc, reduct_handle_t* argv) \
    { \
        REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, _label); \
        double f = reduct_handle_require_number(reduct, argv[0]); \
        return REDUCT_HANDLE_FROM_NUMBER((double)_func(f)); \
    }

REDUCT_MATH_UNARY_FLOAT_IMPL("sin", reduct_standard_sin, sin)
REDUCT_MATH_UNARY_FLOAT_IMPL("cos", reduct_standard_cos, cos)
REDUCT_MATH_UNARY_FLOAT_IMPL("tan", reduct_standard_tan, tan)
REDUCT_MATH_UNARY_FLOAT_IMPL("asin", reduct_standard_asin, asin)
REDUCT_MATH_UNARY_FLOAT_IMPL("acos", reduct_standard_acos, acos)
REDUCT_MATH_UNARY_FLOAT_IMPL("atan", reduct_standard_atan, atan)
REDUCT_MATH_UNARY_FLOAT_IMPL("sinh", reduct_standard_sinh, sinh)
REDUCT_MATH_UNARY_FLOAT_IMPL("cosh", reduct_standard_cosh, cosh)
REDUCT_MATH_UNARY_FLOAT_IMPL("tanh", reduct_standard_tanh, tanh)
REDUCT_MATH_UNARY_FLOAT_IMPL("asinh", reduct_standard_asinh, asinh)
REDUCT_MATH_UNARY_FLOAT_IMPL("acosh", reduct_standard_acosh, acosh)
REDUCT_MATH_UNARY_FLOAT_IMPL("atanh", reduct_standard_atanh, atanh)

static reduct_handle_t reduct_standard_atan2(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "atan2");

    reduct_handle_t y = argv[0];
    reduct_handle_t x = argv[1];

    double yf = reduct_handle_require_number(reduct, y);
    double xf = reduct_handle_require_number(reduct, x);
    return REDUCT_HANDLE_FROM_NUMBER((double)atan2(yf, xf));
}

static reduct_handle_t reduct_standard_rand(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 2, "rand!");

    reduct_handle_t minVal = argv[0];

    reduct_handle_t maxVal = argv[1];

    double mn = reduct_handle_require_number(reduct, minVal);
    double mx = reduct_handle_require_number(reduct, maxVal);
    double r = (double)rand() / (double)RAND_MAX;
    return REDUCT_HANDLE_FROM_NUMBER(mn + r * (mx - mn));
}

static reduct_handle_t reduct_standard_seed(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    assert(reduct != NULL);
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "seed!");

    reduct_handle_t val = argv[0];

    int64_t i = (int64_t)reduct_handle_require_number(reduct, val);
    srand((unsigned int)i);
    return REDUCT_HANDLE_NONE();
}

/// The `(eval ...)` native. Its implementation stays `reduct_eval`, which is part of the C API.
static reduct_handle_t reduct_standard_eval(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "eval");

    return reduct_eval(reduct, argv[0]);
}

static reduct_handle_t reduct_standard_exact_equal(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "exact==");
    assert(reduct != NULL);
    if (argc < 2)
    {
        return REDUCT_HANDLE_TRUE();
    }
    for (size_t i = 0; i < argc - 1; i++)
    {
        if (!reduct_handle_is_equal(reduct, argv[i], argv[i + 1]))
        {
            return REDUCT_HANDLE_FALSE();
        }
    }
    return REDUCT_HANDLE_TRUE();
}

static reduct_handle_t reduct_standard_exact_not_equal(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_AT_LEAST(reduct, argc, 1, "exact!=");
    assert(reduct != NULL);
    if (argc < 2)
    {
        return REDUCT_HANDLE_TRUE();
    }
    for (size_t i = 0; i < argc - 1; i++)
    {
        if (reduct_handle_is_equal(reduct, argv[i], argv[i + 1]))
        {
            return REDUCT_HANDLE_FALSE();
        }
    }
    return REDUCT_HANDLE_TRUE();
}

static reduct_handle_t reduct_standard_range(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_RANGE(reduct, argc, 1, 3, "range");

    reduct_handle_t start = argc >= 2 ? argv[0] : REDUCT_HANDLE_FROM_NUMBER((double)0);
    reduct_handle_t end = argc == 1 ? argv[0] : argv[1];

    reduct_handle_t step = argc == 3 ? argv[2] : REDUCT_HANDLE_NONE();

    int64_t startVal = (int64_t)reduct_handle_require_number(reduct, start);
    int64_t endVal = (int64_t)reduct_handle_require_number(reduct, end);
    int64_t stepVal = REDUCT_HANDLE_IS_NONE(step) ? 1 : (int64_t)reduct_handle_require_number(reduct, step);

    REDUCT_ERROR_ASSERT(reduct, stepVal != 0, "range: step must not be zero");

    size_t count = 0;
    if (stepVal > 0)
    {
        if (endVal > startVal)
        {
            count = (size_t)((endVal - startVal + stepVal - 1) / stepVal);
        }
    }
    else
    {
        if (startVal > endVal)
        {
            count = (size_t)((startVal - endVal - stepVal - 1) / -stepVal);
        }
    }

    reduct_list_t* list = reduct_list_new(reduct, count);

    int64_t current = startVal;
    for (size_t i = 0; i < count; i++)
    {
        list->handles[i] = REDUCT_HANDLE_FROM_NUMBER((double)current);
        current += stepVal;
    }

    return REDUCT_HANDLE_FROM_LIST(list);
}

static reduct_handle_t reduct_standard_number(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "number");

    reduct_handle_t arg = argv[0];

    if (REDUCT_HANDLE_IS_NUMBER(arg))
    {
        return arg;
    }

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_STRING(arg), "expected a number or a string, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(arg));

    reduct_string_t* string = REDUCT_HANDLE_TO_STRING(arg);
    double value = 0.0;
    REDUCT_ERROR_ASSERT(reduct, reduct_number_parse(string->chars, string->length, &value),
        "string is not a number, got '%.*s'", (int)string->length, string->chars);

    return REDUCT_HANDLE_FROM_NUMBER(value);
}

static reduct_handle_t reduct_standard_string(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "string");

    reduct_handle_t arg = argv[0];

    if (REDUCT_HANDLE_IS_STRING(arg))
    {
        return arg;
    }

    REDUCT_ERROR_ASSERT(reduct, REDUCT_HANDLE_IS_NUMBER(arg), "expected a number or a string, got %s",
        REDUCT_HANDLE_GET_TYPE_STRING(arg));

    char text[REDUCT_NUMBER_MAX_LENGTH + 1];
    reduct_number_format(text, sizeof(text), REDUCT_HANDLE_TO_NUMBER(arg));

    return REDUCT_HANDLE_CREATE_STRING(reduct, text);
}

static reduct_handle_t reduct_standard_parse(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 1, "parse");

    reduct_handle_t arg = argv[0];

    const char* str;
    size_t len;
    reduct_handle_string_data(reduct, arg, &str, &len);
    return reduct_parse(reduct, str, len, "<parse>");
}

static reduct_handle_t reduct_standard_world(reduct_t* reduct, size_t argc, reduct_handle_t* argv)
{
    REDUCT_STANDARD_ASSERT_ARGC_EQ(reduct, argc, 0, "world!");
    (void)argv;
    return REDUCT_HANDLE_CREATE_LIST(reduct, 0);
}

REDUCT_API void reduct_standard_register(reduct_t* reduct, reduct_standard_sets_t sets)
{
    assert(reduct != NULL);

    if (sets & REDUCT_STANDARD_STATE)
    {
        static reduct_native_def_t natives[] = {
            {"world!", reduct_standard_world, NULL},
        };
        reduct_native_register(reduct, natives, REDUCT_ARRAY_SIZE(natives));
    }
    if (sets & REDUCT_STANDARD_ERROR)
    {
        static reduct_native_def_t natives[] = {
            {"assert!", reduct_standard_assert, NULL},
            {"throw!", reduct_standard_throw, NULL},
            {"try", reduct_standard_try, NULL},
        };
        reduct_native_register(reduct, natives, REDUCT_ARRAY_SIZE(natives));
    }
    if (sets & REDUCT_STANDARD_HIGHER_ORDER)
    {
        static reduct_native_def_t natives[] = {
            {"map", reduct_standard_map, NULL},
            {"filter", reduct_standard_filter, NULL},
            {"reduce", reduct_standard_reduce, NULL},
            {"apply", reduct_standard_apply, NULL},
            {"any?", reduct_standard_any, NULL},
            {"all?", reduct_standard_all, NULL},
            {"sort", reduct_standard_sort, NULL},
            {"find", reduct_standard_find, NULL},
        };
        reduct_native_register(reduct, natives, REDUCT_ARRAY_SIZE(natives));
    }
    if (sets & REDUCT_STANDARD_SEQUENCES)
    {
        static reduct_native_def_t natives[] = {
            {"len", reduct_standard_len, NULL},
            {"nth", reduct_standard_nth, NULL},
            {"range", reduct_standard_range, NULL},
            {"repeat", reduct_standard_repeat, NULL},
            {"concat", reduct_standard_concat, NULL},
            {"append", reduct_standard_append, NULL},
            {"prepend", reduct_standard_prepend, NULL},
            {"first", reduct_standard_first, NULL},
            {"last", reduct_standard_last, NULL},
            {"rest", reduct_standard_rest, NULL},
            {"init", reduct_standard_init, NULL},
            {"slice", reduct_standard_slice, NULL},
            {"assoc", reduct_standard_assoc, NULL},
            {"dissoc", reduct_standard_dissoc, NULL},
            {"update", reduct_standard_update, NULL},
            {"index-of", reduct_standard_index_of, NULL},
            {"reverse", reduct_standard_reverse, NULL},
            {"flatten", reduct_standard_flatten, NULL},
            {"contains?", reduct_standard_contains, NULL},
            {"replace", reduct_standard_replace, NULL},
            {"unique", reduct_standard_unique, NULL},
            {"chunk", reduct_standard_chunk, NULL},
            {"get-in", reduct_standard_get_in, NULL},
            {"assoc-in", reduct_standard_assoc_in, NULL},
            {"dissoc-in", reduct_standard_dissoc_in, NULL},
            {"update-in", reduct_standard_update_in, NULL},
            {"keys", reduct_standard_keys, NULL},
            {"values", reduct_standard_values, NULL},
            {"merge", reduct_standard_merge, NULL},
            {"explode", reduct_standard_explode, NULL},
            {"implode", reduct_standard_implode, NULL},
        };
        reduct_native_register(reduct, natives, REDUCT_ARRAY_SIZE(natives));
    }
    if (sets & REDUCT_STANDARD_STRING)
    {
        static reduct_native_def_t natives[] = {
            {"starts-with?", reduct_standard_starts_with, NULL},
            {"ends-with?", reduct_standard_ends_with, NULL},
            {"join", reduct_standard_join, NULL},
            {"split", reduct_standard_split, NULL},
            {"upper", reduct_standard_upper, NULL},
            {"lower", reduct_standard_lower, NULL},
            {"trim", reduct_standard_trim, NULL},
        };
        reduct_native_register(reduct, natives, REDUCT_ARRAY_SIZE(natives));
    }
    if (sets & REDUCT_STANDARD_INTROSPECTION)
    {
        static reduct_native_def_t natives[] = {
            {"string?", reduct_standard_is_string, NULL},
            {"number?", reduct_standard_is_number, NULL},
            {"lambda?", reduct_standard_is_lambda, NULL},
            {"native?", reduct_standard_is_native, NULL},
            {"callable?", reduct_standard_is_callable, NULL},
            {"list?", reduct_standard_is_list, NULL},
            {"empty?", reduct_standard_is_empty, NULL},
            {"true?", reduct_standard_is_true, NULL},
            {"false?", reduct_standard_is_false, NULL},
            {"none?", reduct_standard_is_none, NULL},
            {"exact==", reduct_standard_exact_equal, NULL},
            {"exact!=", reduct_standard_exact_not_equal, NULL},
        };
        reduct_native_register(reduct, natives, REDUCT_ARRAY_SIZE(natives));
    }
    if (sets & REDUCT_STANDARD_TYPE_CASTING)
    {
        static reduct_native_def_t natives[] = {
            {"number", reduct_standard_number, NULL},
            {"string", reduct_standard_string, NULL},
        };
        reduct_native_register(reduct, natives, REDUCT_ARRAY_SIZE(natives));
    }
    if (sets & REDUCT_STANDARD_IO)
    {
        static reduct_native_def_t natives[] = {
            {"stdin", reduct_standard_stdin, NULL},
            {"stdout", reduct_standard_stdout, NULL},
            {"stderr", reduct_standard_stderr, NULL},
            {"open!", reduct_standard_open, NULL},
            {"close!", reduct_standard_close, NULL},
            {"read!", reduct_standard_read, NULL},
            {"read-line!", reduct_standard_read_line, NULL},
            {"read-lines!", reduct_standard_read_lines, NULL},
            {"read-all!", reduct_standard_read_all, NULL},
            {"write!", reduct_standard_write, NULL},
            {"write-line!", reduct_standard_write_line, NULL},
            {"flush!", reduct_standard_flush, NULL},
            {"seek!", reduct_standard_seek, NULL},
            {"tell!", reduct_standard_tell, NULL},
            {"read-file!", reduct_standard_read_file, NULL},
            {"write-file!", reduct_standard_write_file, NULL},
            {"append-file!", reduct_standard_append_file, NULL},
            {"to-file!", reduct_standard_to_file, NULL},
            {"stat!", reduct_standard_stat, NULL},
            {"read-dir!", reduct_standard_read_dir, NULL},
            {"remove!", reduct_standard_remove, NULL},
            {"rename!", reduct_standard_rename, NULL},
            {"mkdir!", reduct_standard_mkdir, NULL},
            {"cwd!", reduct_standard_cwd, NULL},
            {"chdir!", reduct_standard_chdir, NULL},
            {"print!", reduct_standard_print, NULL},
            {"println!", reduct_standard_println, NULL},
            {"echo!", reduct_standard_echo, NULL},
        };
        reduct_native_register(reduct, natives, REDUCT_ARRAY_SIZE(natives));
    }
    if (sets & REDUCT_STANDARD_SYSTEM)
    {
        static reduct_native_def_t natives[] = {
            {"eval", reduct_standard_eval, NULL},
            {"parse", reduct_standard_parse, NULL},
            {"run", reduct_standard_run, NULL},
            {"ord", reduct_standard_ord, NULL},
            {"chr", reduct_standard_chr, NULL},
            {"format", reduct_standard_format, NULL},
            {"now!", reduct_standard_now, NULL},
            {"uptime!", reduct_standard_uptime, NULL},
            {"env!", reduct_standard_env, NULL},
            {"args!", reduct_standard_args, NULL},
        };
        reduct_native_register(reduct, natives, REDUCT_ARRAY_SIZE(natives));
    }
    if (sets & REDUCT_STANDARD_MATH)
    {
        static reduct_native_def_t natives[] = {
            {"min", reduct_standard_min, NULL},
            {"max", reduct_standard_max, NULL},
            {"clamp", reduct_standard_clamp, NULL},
            {"abs", reduct_standard_abs, NULL},
            {"floor", reduct_standard_floor, NULL},
            {"ceil", reduct_standard_ceil, NULL},
            {"round", reduct_standard_round, NULL},
            {"pow", reduct_standard_pow, NULL},
            {"exp", reduct_standard_exp, NULL},
            {"log", reduct_standard_log, NULL},
            {"sqrt", reduct_standard_sqrt, NULL},
            {"sin", reduct_standard_sin, NULL},
            {"cos", reduct_standard_cos, NULL},
            {"tan", reduct_standard_tan, NULL},
            {"asin", reduct_standard_asin, NULL},
            {"acos", reduct_standard_acos, NULL},
            {"atan", reduct_standard_atan, NULL},
            {"atan2", reduct_standard_atan2, NULL},
            {"sinh", reduct_standard_sinh, NULL},
            {"cosh", reduct_standard_cosh, NULL},
            {"tanh", reduct_standard_tanh, NULL},
            {"asinh", reduct_standard_asinh, NULL},
            {"acosh", reduct_standard_acosh, NULL},
            {"atanh", reduct_standard_atanh, NULL},
            {"rand!", reduct_standard_rand, NULL},
            {"seed!", reduct_standard_seed, NULL},
        };
        reduct_native_register(reduct, natives, REDUCT_ARRAY_SIZE(natives));
    }
}

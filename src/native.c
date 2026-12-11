#include <reduct/core.h>
#include <reduct/handle.h>
#include <reduct/item.h>
#include <reduct/native.h>
#include <reduct/string.h>

typedef struct reduct_native_entry
{
    uint32_t hash;             
    uint32_t length;      
    reduct_native_fn nativeFn;            
    reduct_native_intrinsic_fn intrinsicFn;
    char* name;                            
    struct reduct_item* value;              
} reduct_native_entry_t;

REDUCT_API void reduct_native_global_init(reduct_native_global_t* global)
{
    assert(global != NULL);
    global->map = NULL;
    global->size = 0;
    global->capacity = 0;
    global->mask = 0;
    reduct_rwmutex_init(&global->mutex);
}

REDUCT_API void reduct_native_global_deinit(reduct_native_global_t* global)
{
    assert(global != NULL);
    if (global->map != NULL)
    {
        for (size_t i = 0; i < global->capacity; i++)
        {
            if (global->map[i].name != NULL)
            {
                free(global->map[i].name);
            }
        }
        free(global->map);
    }

    reduct_rwmutex_destroy(&global->mutex);
}

static inline reduct_native_entry_t* reduct_native_map_find_unlocked(reduct_t* reduct, uint32_t hash, const char* str,
    size_t len)
{
    reduct_native_global_t* global = &reduct->global->native;
    if (global->map == NULL)
    {
        return NULL;
    }

    size_t index = hash & global->mask;
    size_t step = 1;

    while (global->map[index].name != NULL)
    {
        reduct_native_entry_t* entry = &global->map[index];
        if (entry->hash == hash && entry->length == len && memcmp(entry->name, str, len) == 0)
        {
            return entry;
        }
        index = (index + step) & global->mask;
        step++;
    }

    return NULL;
}

static inline bool reduct_native_map_grow(reduct_t* reduct)
{
    reduct_native_global_t* global = &reduct->global->native;
    size_t oldCapacity = global->capacity;
    reduct_native_entry_t* oldMap = global->map;

    global->capacity = oldCapacity * REDUCT_NATIVE_MAP_GROWTH;
    global->mask = global->capacity - 1;
    global->map = calloc(global->capacity, sizeof(reduct_native_entry_t));
    if (global->map == NULL)
    {
        global->capacity = oldCapacity;
        global->mask = oldCapacity - 1;
        global->map = oldMap;
        REDUCT_ERROR_INTERNAL(reduct, "out of memory");
    }

    for (size_t i = 0; i < oldCapacity; i++)
    {
        if (oldMap[i].name == NULL)
        {
            continue;
        }

        size_t index = oldMap[i].hash & global->mask;
        size_t step = 1;
        while (global->map[index].name != NULL)
        {
            index = (index + step) & global->mask;
            step++;
        }
        global->map[index] = oldMap[i];
    }

    if (oldMap != NULL)
    {
        free(oldMap);
    }
    return true;
}

static inline reduct_native_entry_t* reduct_native_map_insert(reduct_t* reduct, uint32_t hash, const char* name,
    size_t len)
{
    reduct_native_global_t* env = &reduct->global->native;
    if (env->map == NULL)
    {
        env->capacity = REDUCT_NATIVE_MAP_INITIAL;
        env->mask = env->capacity - 1;
        env->size = 0;
        env->map = calloc(env->capacity, sizeof(reduct_native_entry_t));
        if (env->map == NULL)
        {
            REDUCT_ERROR_INTERNAL(reduct, "out of memory");
        }
    }

    if (env->size * 4 > env->capacity * 3)
    {
        reduct_native_map_grow(reduct);
    }

    size_t index = hash & env->mask;
    size_t step = 1;
    while (env->map[index].name != NULL)
    {
        index = (index + step) & env->mask;
        step++;
    }

    reduct_native_entry_t* entry = &env->map[index];
    entry->hash = hash;
    entry->length = len;
    entry->name = malloc(len + 1);
    if (entry->name == NULL)
    {
        REDUCT_ERROR_INTERNAL(reduct, "out of memory");
    }
    memcpy(entry->name, name, len);
    entry->name[len] = '\0';

    env->size++;
    return entry;
}

REDUCT_API void reduct_native_register(reduct_t* reduct, const reduct_native_def_t* array, size_t count)
{
    assert(reduct != NULL);
    assert(array != NULL || count == 0);

    reduct_rwmutex_write_lock(&reduct->global->native.mutex);

    for (size_t i = 0; i < count; i++)
    {
        const reduct_native_def_t* native = &array[i];
        size_t len = strlen(native->name);
        uint32_t hash = reduct_hash(native->name, len);

        reduct_native_entry_t* entry = reduct_native_map_find_unlocked(reduct, hash, native->name, len);
        if (entry != NULL)
        {
            entry->nativeFn = native->nativeFn;
            entry->intrinsicFn = native->intrinsicFn;

            if (entry->value != NULL)
            {
                if (native->nativeFn != NULL)
                {
                    entry->value->native.function = native->nativeFn;
                }
                else
                {
                    reduct_item_release(entry->value);
                    entry->value = NULL;
                }
            }
            continue;
        }

        entry = reduct_native_map_insert(reduct, hash, native->name, len);
        entry->nativeFn = native->nativeFn;
        entry->intrinsicFn = native->intrinsicFn;
        entry->value = NULL;
    }

    reduct_rwmutex_write_unlock(&reduct->global->native.mutex);
}

REDUCT_API reduct_native_t* reduct_native_new(reduct_t* reduct, reduct_native_fn function, const char* name, size_t len)
{
    assert(reduct != NULL);
    assert(function != NULL);
    assert(name != NULL || len == 0);

    REDUCT_ERROR_ASSERT(reduct, len <= UINT32_MAX, "native name is too long, the maximum length is %u", UINT32_MAX);

    reduct_item_t* item = reduct_item_new(reduct);
    item->type = REDUCT_ITEM_TYPE_NATIVE;

    reduct_native_t* native = &item->native;
    native->length = 0;
    native->function = function;
    native->name = NULL;
    native->nameLength = 0;

    if (name != NULL && len != 0)
    {
        native->name = malloc(len + 1);
        if (native->name == NULL)
        {
            REDUCT_ERROR_INTERNAL(reduct, "out of memory");
        }

        memcpy(native->name, name, len);
        native->name[len] = '\0';
        native->nameLength = (uint32_t)len;
    }

    return native;
}

static inline reduct_item_t* reduct_native_entry_value(reduct_t* reduct, reduct_native_entry_t* entry)
{
    assert(reduct != NULL);
    assert(entry != NULL);

    if (entry->value != NULL || entry->nativeFn == NULL)
    {
        return entry->value;
    }

    reduct_item_t* value = REDUCT_NATIVE_TO_ITEM(reduct_native_new(reduct, entry->nativeFn, entry->name, entry->length));
    reduct_item_retain(value);
    entry->value = value;

    return value;
}

REDUCT_API reduct_native_resolution_t reduct_native_resolve(reduct_t* reduct, reduct_string_t* string)
{
    assert(reduct != NULL);
    assert(string != NULL);

    uint32_t hash = reduct_string_hash(string);

    reduct_native_resolution_t resolution = {REDUCT_HANDLE_NONE, NULL};

    bool callable = false;

    reduct_rwmutex_read_lock(&reduct->global->native.mutex);
    reduct_native_entry_t* entry = reduct_native_map_find_unlocked(reduct, hash, string->chars, string->length);
    if (entry != NULL)
    {
        resolution.intrinsic = entry->intrinsicFn;
        callable = entry->nativeFn != NULL;
        if (entry->value != NULL)
        {
            resolution.native = REDUCT_HANDLE_FROM_ITEM(entry->value);
        }
    }
    reduct_rwmutex_read_unlock(&reduct->global->native.mutex);

    if (callable && REDUCT_HANDLE_IS_NONE(resolution.native))
    {
        reduct_rwmutex_write_lock(&reduct->global->native.mutex);
        entry = reduct_native_map_find_unlocked(reduct, hash, string->chars, string->length);
        if (entry != NULL)
        {
            resolution.intrinsic = entry->intrinsicFn;
            reduct_item_t* value = reduct_native_entry_value(reduct, entry);
            if (value != NULL)
            {
                resolution.native = REDUCT_HANDLE_FROM_ITEM(value);
            }
        }
        reduct_rwmutex_write_unlock(&reduct->global->native.mutex);
    }

    return resolution;
}

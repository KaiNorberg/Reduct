#include "reduct/arena.h"
#include "reduct/sync.h"
#include <reduct/char.h>
#include <reduct/core.h>
#include <reduct/defs.h>
#include <reduct/error.h>
#include <reduct/gc.h>
#include <reduct/item.h>
#include <reduct/string.h>

#include <assert.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

REDUCT_API void reduct_string_global_init(reduct_string_global_t* global)
{
    assert(global != NULL);
    global->map = NULL;
    global->size = 0;
    global->capacity = 0;
    global->mask = 0;
    global->tombstones = 0;
    reduct_rwmutex_init(&global->mutex);
}

REDUCT_API void reduct_string_global_deinit(reduct_string_global_t* global)
{
    assert(global != NULL);
    if (global->map != NULL)
    {
        free(global->map);
        global->map = NULL;
    }
    global->size = 0;
    global->capacity = 0;
    global->mask = 0;
    global->tombstones = 0;
    reduct_rwmutex_destroy(&global->mutex);
}

static inline bool reduct_string_map_is_alive(reduct_string_t* slot)
{
    return slot != NULL && slot != REDUCT_STRING_TOMBSTONE;
}

static inline size_t reduct_string_map_find(reduct_t* reduct, uint32_t hash, const char* str, size_t len,
    reduct_string_lookup_flags_t flags)
{
    assert(reduct != NULL);
    assert(str != NULL);
    assert(reduct->global->string.capacity != 0);
    assert((reduct->global->string.capacity & (reduct->global->string.capacity - 1)) == 0);
    assert(reduct->global->string.size <= reduct->global->string.capacity);

    bool wantQuoted = (flags & REDUCT_STRING_LOOKUP_QUOTED) != 0;

    size_t index = hash & reduct->global->string.mask;
    size_t step = 1;

    size_t tombstoneIndex = REDUCT_STRING_INDEX_NONE;

    while (reduct->global->string.map[index] != NULL)
    {
        reduct_string_t* string = reduct->global->string.map[index];

        if (string == REDUCT_STRING_TOMBSTONE)
        {
            if (tombstoneIndex == REDUCT_STRING_INDEX_NONE)
            {
                tombstoneIndex = index;
            }
        }
        else
        {
            bool isQuoted = (string->flags & REDUCT_STRING_FLAG_QUOTED) != 0;

            if (string->hash == hash && isQuoted == wantQuoted && reduct_string_is_equal(string, str, len))
            {
                return index;
            }
        }

        index = (index + step) & reduct->global->string.mask;
        step++;
    }

    if (tombstoneIndex != REDUCT_STRING_INDEX_NONE)
    {
        return tombstoneIndex;
    }

    return index;
}

static inline size_t reduct_string_map_find_or_alloc(reduct_t* reduct, uint32_t hash, const char* str, size_t len,
    reduct_string_lookup_flags_t flags)
{
    assert(reduct != NULL);
    assert(str != NULL);

    if (reduct->global->string.capacity == 0)
    {
        reduct->global->string.capacity = REDUCT_STRING_MAP_INITIAL;
        reduct->global->string.mask = reduct->global->string.capacity - 1;
        reduct->global->string.tombstones = 0;
        reduct->global->string.map = calloc(reduct->global->string.capacity, sizeof(reduct_string_t*));
        if (reduct->global->string.map == NULL)
        {
            REDUCT_ERROR_INTERNAL(reduct, "out of memory");
        }
    }

    size_t occupied = reduct->global->string.size + reduct->global->string.tombstones;
    if (occupied * 4 > reduct->global->string.capacity * 3)
    {
        size_t oldCapacity = reduct->global->string.capacity;
        reduct_string_t** oldMap = reduct->global->string.map;

        reduct->global->string.capacity = oldCapacity * REDUCT_STRING_MAP_GROWTH;
        reduct->global->string.mask = reduct->global->string.capacity - 1;
        reduct->global->string.tombstones = 0;
        reduct->global->string.map = calloc(reduct->global->string.capacity, sizeof(reduct_string_t*));
        if (reduct->global->string.map == NULL)
        {
            REDUCT_ERROR_INTERNAL(reduct, "out of memory");
        }

        for (size_t i = 0; i < oldCapacity; i++)
        {
            reduct_string_t* string = oldMap[i];

            if (!reduct_string_map_is_alive(string))
            {
                continue;
            }

            size_t index = string->hash & reduct->global->string.mask;
            size_t step = 1;
            while (reduct->global->string.map[index] != NULL)
            {
                index = (index + step) & reduct->global->string.mask;
                step++;
            }

            reduct->global->string.map[index] = string;
            string->index = (uint32_t)index;
        }

        if (oldMap != NULL)
        {
            free(oldMap);
        }
    }

    size_t index = reduct_string_map_find(reduct, hash, str, len, flags);

    if (reduct_string_map_is_alive(reduct->global->string.map[index]))
    {
        return index;
    }

    if (reduct->global->string.map[index] == REDUCT_STRING_TOMBSTONE)
    {
        reduct->global->string.tombstones--;
    }

    reduct->global->string.size++;
    return index;
}

static inline void reduct_string_map_update(reduct_t* reduct, reduct_string_t* string, size_t newIndex, uint32_t hash)
{
    assert(reduct != NULL);
    assert(string != NULL);

    if (string->index != REDUCT_STRING_INDEX_NONE)
    {
        reduct->global->string.map[string->index] = REDUCT_STRING_TOMBSTONE;
        reduct->global->string.tombstones++;
    }

    reduct->global->string.map[newIndex] = string;
    string->index = (uint32_t)newIndex;
    string->hash = hash;
}

REDUCT_API bool reduct_string_is_equal(reduct_string_t* string, const char* str, size_t len)
{
    if (string->length != len)
    {
        return false;
    }

    return memcmp(string->chars, str, len) == 0;
}

REDUCT_API reduct_string_t* reduct_string_new(reduct_t* reduct, size_t len)
{
    REDUCT_ERROR_ASSERT(reduct, len <= UINT32_MAX, "string is too long, the maximum length is %u", UINT32_MAX);

    reduct_item_t* item = reduct_item_new(reduct);
    item->type = REDUCT_ITEM_TYPE_STRING;

    reduct_string_t* string = &item->string;
    string->hash = 0;
    string->index = REDUCT_STRING_INDEX_NONE;
    string->flags = 0;
    string->chars = NULL;
    string->length = (uint32_t)len;

    if (len <= REDUCT_STRING_SMALL_MAX)
    {
        string->chars = string->smallChars;
    }
    else
    {
        reduct_arena_chunk_t chunk;
        reduct_arena_alloc(reduct, len, &chunk);
        string->chars = chunk.data;
        string->arena = chunk.arena;
        string->flags |= REDUCT_STRING_FLAG_LARGE;
    }

    return string;
}

REDUCT_API reduct_string_t* reduct_string_new_quoted(reduct_t* reduct, size_t len)
{
    assert(reduct != NULL);

    reduct_string_t* string = reduct_string_new(reduct, len);
    string->flags |= REDUCT_STRING_FLAG_QUOTED | REDUCT_STRING_FLAG_DECODED;
    return string;
}

REDUCT_API reduct_string_t* reduct_string_new_cstr(struct reduct* reduct, const char* str)
{
    assert(reduct != NULL);
    assert(str != NULL);

    return reduct_string_new_buffer(reduct, str, strlen(str));
}

REDUCT_API reduct_string_t* reduct_string_new_native(struct reduct* reduct, reduct_native_fn native)
{
    assert(reduct != NULL);

    reduct_string_t* string = reduct_string_new(reduct, 0);
    string->native = native;
    string->flags |= REDUCT_STRING_FLAG_NATIVE | REDUCT_STRING_FLAG_NATIVE_CHECKED;
    return string;
}

static inline void reduct_string_normalize_escape(reduct_string_t* string)
{
    assert(string != NULL);

    char* str = string->chars;
    size_t len = string->length;
    size_t j = 0;
    for (size_t i = 0; i < len; i++)
    {
        if (str[i] != '\\' || i + 1 >= len)
        {
            str[j++] = str[i];
            continue;
        }

        const char escaped = str[i + 1];
        const reduct_char_info_t* info = &reductCharTable[(unsigned char)escaped];
        if (info->decodeEscape != 0)
        {
            str[j++] = info->decodeEscape;
            i++;
            continue;
        }

        if (escaped == 'x' && i + 3 < len && REDUCT_CHAR_IS_HEX_DIGIT(str[i + 2]) &&
            REDUCT_CHAR_IS_HEX_DIGIT(str[i + 3]))
        {
            unsigned char high = reductCharTable[(unsigned char)str[i + 2]].integer;
            unsigned char low = reductCharTable[(unsigned char)str[i + 3]].integer;
            str[j++] = (char)((high << 4) | low);
            i += 3;
            continue;
        }

        str[j++] = '\\';
        str[j++] = escaped;
        i++;
    }
    string->length = (uint32_t)j;
}

REDUCT_API reduct_string_t* reduct_string_lookup(reduct_t* reduct, const char* str, size_t len,
    reduct_string_lookup_flags_t flags)
{
    assert(reduct != NULL);
    assert(str != NULL);

    uint32_t hash = reduct_hash(str, len);

    reduct_rwmutex_read_lock(&reduct->global->string.mutex);
    if (REDUCT_LIKELY(reduct->global->string.capacity != 0))
    {
        size_t index = reduct_string_map_find(reduct, hash, str, len, flags);
        reduct_string_t* string = reduct->global->string.map[index];
        if (reduct_string_map_is_alive(string))
        {
            reduct_rwmutex_read_unlock(&reduct->global->string.mutex);
            return string;
        }
    }
    reduct_rwmutex_read_unlock(&reduct->global->string.mutex);

    reduct_rwmutex_write_lock(&reduct->global->string.mutex);

    size_t index = reduct_string_map_find_or_alloc(reduct, hash, str, len, flags);
    if (reduct_string_map_is_alive(reduct->global->string.map[index]))
    {
        reduct_string_t* string = reduct->global->string.map[index];
        reduct_rwmutex_write_unlock(&reduct->global->string.mutex);
        return string;
    }

    reduct_string_t* string = reduct_string_new(reduct, len);
    memcpy(string->chars, str, len);

    string->hash = hash;
    string->index = (uint32_t)index;
    reduct->global->string.map[index] = string;

    if (flags & REDUCT_STRING_LOOKUP_QUOTED)
    {
        string->flags |= REDUCT_STRING_FLAG_QUOTED;

        if (!(flags & REDUCT_STRING_LOOKUP_DECODED))
        {
            reduct_string_normalize_escape(string);
            uint32_t hash = reduct_hash(string->chars, string->length);
            reduct_string_map_update(reduct, string, index, hash);
        }

        string->flags |= REDUCT_STRING_FLAG_DECODED;
    }

    reduct_rwmutex_write_unlock(&reduct->global->string.mutex);
    return string;
}

REDUCT_API reduct_string_lookup_flags_t reduct_string_get_lookup_flags(reduct_string_t* string)
{
    assert(string != NULL);

    reduct_string_lookup_flags_t flags = REDUCT_STRING_LOOKUP_NONE;
    if (string->flags & REDUCT_STRING_FLAG_QUOTED)
    {
        flags |= REDUCT_STRING_LOOKUP_QUOTED;
    }

    if (string->flags & REDUCT_STRING_FLAG_DECODED)
    {
        flags |= REDUCT_STRING_LOOKUP_DECODED;
    }
    return flags;
}

REDUCT_API void reduct_string_retain(reduct_t* reduct, reduct_string_t* string)
{
    assert(reduct != NULL);
    if (string == NULL)
    {
        return;
    }

    reduct_item_retain(REDUCT_STRING_TO_ITEM(string));
}

REDUCT_API void reduct_string_release(reduct_t* reduct, reduct_string_t* string)
{
    assert(reduct != NULL);
    if (string == NULL)
    {
        return;
    }

    reduct_item_release(REDUCT_STRING_TO_ITEM(string));
}

REDUCT_API void reduct_string_check_native(reduct_t* reduct, reduct_string_t* string)
{
    assert(reduct != NULL);
    assert(string != NULL);

    if (string->flags & REDUCT_STRING_FLAG_NATIVE_CHECKED)
    {
        return;
    }
    string->flags |= REDUCT_STRING_FLAG_NATIVE_CHECKED;

    uint32_t hash = string->hash;
    if (hash == 0)
    {
        hash = reduct_hash(string->chars, string->length);
    }

    reduct_native_entry_t* entry = reduct_native_map_find(reduct, hash, string->chars, string->length);
    if (entry == NULL)
    {
        return;
    }

    if (entry->nativeFn != NULL)
    {
        string->native = entry->nativeFn;
        string->flags |= REDUCT_STRING_FLAG_NATIVE;
    }

    if (entry->intrinsicFn != NULL)
    {
        string->intrinsic = entry->intrinsicFn;
        string->flags |= REDUCT_STRING_FLAG_INTRINSIC;
    }
}

static inline reduct_string_flags_t reduct_string_text_flags(reduct_string_t* string)
{
    assert(string != NULL);

    return string->flags & (REDUCT_STRING_FLAG_QUOTED | REDUCT_STRING_FLAG_DECODED);
}

REDUCT_API reduct_string_t* reduct_string_substr(struct reduct* reduct, reduct_string_t* string, size_t start,
    size_t len)
{
    assert(reduct != NULL);
    assert(string != NULL);

    if (len == 0)
    {
        reduct_string_t* empty = reduct_string_new(reduct, 0);
        empty->flags |= reduct_string_text_flags(string);
        return empty;
    }

    if (start == 0 && len == string->length)
    {
        return string;
    }

    assert(start + len <= string->length);

    const char* str = string->chars;

    reduct_item_t* subItem = reduct_item_new(reduct);
    subItem->type = REDUCT_ITEM_TYPE_STRING;

    reduct_string_t* subString = &subItem->string;
    subString->length = len;
    subString->hash = 0;
    subString->index = REDUCT_STRING_INDEX_NONE;
    if (string->flags & REDUCT_STRING_FLAG_LARGE)
    {
        subString->flags = REDUCT_STRING_FLAG_LARGE | reduct_string_text_flags(string);
        subString->chars = (char*)str + start;
        subString->arena = string->arena;
    }
    else
    {
        subString->flags = reduct_string_text_flags(string);
        subString->chars = subString->smallChars;
        memcpy(subString->chars, str + start, len);
    }
    return subString;
}

REDUCT_API reduct_string_t* reduct_string_superstr(struct reduct* reduct, reduct_string_t* string, size_t len)
{
    assert(reduct != NULL);
    assert(string != NULL);
    assert(len > string->length);

    if (!(string->flags & REDUCT_STRING_FLAG_LARGE))
    {
        reduct_string_t* superString = reduct_string_new_quoted(reduct, len);
        memcpy(superString->chars, string->chars, string->length);
        return superString;
    }

    reduct_arena_chunk_t source = REDUCT_ARENA_CHUNK(string->arena, string->length, string->chars);
    reduct_arena_chunk_t chunk;
    reduct_arena_alloc_super(reduct, len, &source, &chunk);

    reduct_item_t* superItem = reduct_item_new(reduct);
    superItem->type = REDUCT_ITEM_TYPE_STRING;

    reduct_string_t* superString = &superItem->string;
    superString->length = len;
    superString->hash = 0;
    superString->index = REDUCT_STRING_INDEX_NONE;
    superString->flags = REDUCT_STRING_FLAG_LARGE | REDUCT_STRING_FLAG_QUOTED | REDUCT_STRING_FLAG_DECODED;
    superString->chars = (char*)chunk.data;
    superString->arena = chunk.arena;
    return superString;
}

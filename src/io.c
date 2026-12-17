#include <reduct/core.h>
#include <reduct/error.h>
#include <reduct/io.h>

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

typedef struct reduct_io_stream
{
    FILE* file;
    reduct_io_descriptor_t descriptor;
    unsigned char buffer[REDUCT_IO_STREAM_BUFFER];
    size_t offset;
    size_t buffered;
    bool readable;
    bool writable;
    bool owned;
    bool ended;
} reduct_io_stream_t;

typedef struct reduct_io_path
{
    char stack[256];
    char* heap;
    const char* data;
} reduct_io_path_t;

static void reduct_io_path_init(reduct_t* reduct, reduct_io_path_t* path, const char* data, size_t length)
{
    path->heap = NULL;

    if (memchr(data, '\0', length) != NULL)
    {
        REDUCT_ERROR_THROW(reduct, "a path cannot contain a nul byte");
    }

    if (length < sizeof(path->stack))
    {
        memcpy(path->stack, data, length);
        path->stack[length] = '\0';
        path->data = path->stack;
        return;
    }

    path->heap = malloc(length + 1);
    if (path->heap == NULL)
    {
        REDUCT_ERROR_THROW(reduct, "out of memory");
    }

    memcpy(path->heap, data, length);
    path->heap[length] = '\0';
    path->data = path->heap;
}

static void reduct_io_path_free(reduct_io_path_t* path)
{
    free(path->heap);
    path->heap = NULL;
}

static reduct_io_stream_t* reduct_io_stream_new(FILE* file, reduct_io_descriptor_t descriptor, bool readable,
    bool writable, bool owned)
{
    reduct_io_stream_t* stream = malloc(sizeof(reduct_io_stream_t));
    if (stream == NULL)
    {
        return NULL;
    }

    stream->file = file;
    stream->descriptor = descriptor;
    stream->offset = 0;
    stream->buffered = 0;
    stream->readable = readable;
    stream->writable = writable;
    stream->owned = owned;
    stream->ended = false;
    return stream;
}

static reduct_io_stream_t* reduct_io_resolve(reduct_t* reduct, reduct_io_descriptor_t descriptor)
{
    reduct_io_global_t* local = &reduct->global->io;

    if (descriptor >= local->count || local->streams[descriptor] == NULL)
    {
        REDUCT_ERROR_THROW(reduct, "descriptor %u is not open", (unsigned int)descriptor);
    }

    return local->streams[descriptor];
}

static size_t reduct_io_fetch(reduct_t* reduct, reduct_io_stream_t* stream, void* buffer, size_t count)
{
    const size_t read = fread(buffer, 1, count, stream->file);

    if (read == 0)
    {
        if (ferror(stream->file))
        {
            const int error = errno;
            clearerr(stream->file);
            REDUCT_ERROR_THROW(reduct, "could not read from descriptor %u: %s", (unsigned int)stream->descriptor,
                strerror(error));
        }

        stream->ended = true;
    }

    return read;
}

static bool reduct_io_refill(reduct_t* reduct, reduct_io_stream_t* stream)
{
    if (stream->buffered > 0)
    {
        return true;
    }

    if (stream->ended)
    {
        return false;
    }

    const size_t read = reduct_io_fetch(reduct, stream, stream->buffer, sizeof(stream->buffer));
    if (read == 0)
    {
        return false;
    }

    stream->offset = 0;
    stream->buffered = read;
    return true;
}

static size_t reduct_io_stream_read(reduct_t* reduct, reduct_io_stream_t* stream, void* buffer, size_t count)
{
    unsigned char* output = (unsigned char*)buffer;
    size_t total = 0;

    if (stream->buffered > 0)
    {
        const size_t take = stream->buffered < count ? stream->buffered : count;
        memcpy(output, stream->buffer + stream->offset, take);

        stream->offset += take;
        stream->buffered -= take;
        output += take;
        total += take;
        count -= take;
    }

    if (count == 0)
    {
        return total;
    }

    if (count >= sizeof(stream->buffer))
    {
        return total + reduct_io_fetch(reduct, stream, output, count);
    }

    if (!reduct_io_refill(reduct, stream))
    {
        return total;
    }

    const size_t take = stream->buffered < count ? stream->buffered : count;
    memcpy(output, stream->buffer + stream->offset, take);

    stream->offset += take;
    stream->buffered -= take;
    return total + take;
}

static char* reduct_io_strdup(const char* str)
{
    const size_t length = strlen(str);

    char* copy = malloc(length + 1);
    if (copy == NULL)
    {
        return NULL;
    }

    memcpy(copy, str, length + 1);
    return copy;
}

REDUCT_API void reduct_io_global_init(reduct_io_global_t* global)
{
    assert(global != NULL);
    memset(global, 0, sizeof(*global));

    global->streams = calloc(REDUCT_IO_DESCRIPTOR_RESERVED, sizeof(*global->streams));
    if (global->streams == NULL)
    {
        return;
    }

    global->count = REDUCT_IO_DESCRIPTOR_RESERVED;
    global->capacity = REDUCT_IO_DESCRIPTOR_RESERVED;

    global->streams[REDUCT_IO_DESCRIPTOR_STDIN] =
        reduct_io_stream_new(stdin, REDUCT_IO_DESCRIPTOR_STDIN, true, false, false);
    global->streams[REDUCT_IO_DESCRIPTOR_STDOUT] =
        reduct_io_stream_new(stdout, REDUCT_IO_DESCRIPTOR_STDOUT, false, true, false);
    global->streams[REDUCT_IO_DESCRIPTOR_STDERR] =
        reduct_io_stream_new(stderr, REDUCT_IO_DESCRIPTOR_STDERR, false, true, false);
}

REDUCT_API void reduct_io_global_deinit(reduct_io_global_t* global)
{
    assert(global != NULL);

    for (size_t i = 0; i < global->count; i++)
    {
        reduct_io_stream_t* stream = global->streams[i];
        if (stream == NULL)
        {
            continue;
        }

        if (stream->owned)
        {
            fclose(stream->file);
        }

        free(stream);
    }

    free(global->streams);
    memset(global, 0, sizeof(*global));
}

REDUCT_API reduct_io_descriptor_t reduct_io_open(reduct_t* reduct, const char* path, size_t length,
    reduct_io_mode_t mode)
{
    assert(reduct != NULL);
    assert(mode >= REDUCT_IO_MODE_READ && mode <= REDUCT_IO_MODE_APPEND_UPDATE);

    static const char* modes[] = {"rb", "wb", "ab", "r+b", "w+b", "a+b"};

    reduct_io_path_t resolved;
    reduct_io_path_init(reduct, &resolved, path, length);

    FILE* file = fopen(resolved.data, modes[mode]);
    if (file == NULL)
    {
        const int error = errno;
        reduct_io_path_free(&resolved);
        REDUCT_ERROR_THROW(reduct, "could not open '%.*s': %s", (int)length, path, strerror(error));
    }

    reduct_io_path_free(&resolved);

    reduct_io_global_t* local = &reduct->global->io;
    reduct_io_descriptor_t descriptor = REDUCT_IO_DESCRIPTOR_MAX;

    for (size_t i = REDUCT_IO_DESCRIPTOR_RESERVED; i < local->count; i++)
    {
        if (local->streams[i] == NULL)
        {
            descriptor = (reduct_io_descriptor_t)i;
            break;
        }
    }

    if (descriptor == REDUCT_IO_DESCRIPTOR_MAX)
    {
        if (local->count >= REDUCT_IO_DESCRIPTOR_MAX)
        {
            fclose(file);
            REDUCT_ERROR_THROW(reduct, "too many open streams");
        }

        const size_t capacity = local->capacity > 0 ? local->capacity * 2 : 16;
        reduct_io_stream_t** streams = realloc(local->streams, capacity * sizeof(*streams));
        if (streams == NULL)
        {
            fclose(file);
            REDUCT_ERROR_THROW(reduct, "out of memory");
        }

        memset(streams + local->capacity, 0, (capacity - local->capacity) * sizeof(*streams));
        local->streams = streams;
        local->capacity = capacity;

        descriptor = (reduct_io_descriptor_t)local->count;
        local->count = capacity;
    }

    const bool readable = mode == REDUCT_IO_MODE_READ || mode == REDUCT_IO_MODE_READ_UPDATE ||
        mode == REDUCT_IO_MODE_WRITE_UPDATE || mode == REDUCT_IO_MODE_APPEND_UPDATE;
    const bool writable = mode != REDUCT_IO_MODE_READ;

    reduct_io_stream_t* stream = reduct_io_stream_new(file, descriptor, readable, writable, true);
    if (stream == NULL)
    {
        fclose(file);
        REDUCT_ERROR_THROW(reduct, "out of memory");
    }

    local->streams[descriptor] = stream;
    return descriptor;
}

REDUCT_API void reduct_io_close(reduct_t* reduct, reduct_io_descriptor_t descriptor)
{
    assert(reduct != NULL);
    REDUCT_ERROR_ASSERT(reduct, descriptor >= REDUCT_IO_DESCRIPTOR_RESERVED, "cannot close a standard stream");

    reduct_io_stream_t* stream = reduct_io_resolve(reduct, descriptor);
    reduct->global->io.streams[descriptor] = NULL;

    FILE* file = stream->file;
    const bool owned = stream->owned;
    free(stream);

    if (owned && fclose(file) != 0)
    {
        const int error = errno;
        REDUCT_ERROR_THROW(reduct, "could not close descriptor %u: %s", (unsigned int)descriptor, strerror(error));
    }
}

REDUCT_API size_t reduct_io_read(reduct_t* reduct, reduct_io_descriptor_t descriptor, void* buffer, size_t count)
{
    assert(reduct != NULL);

    reduct_io_stream_t* stream = reduct_io_resolve(reduct, descriptor);
    REDUCT_ERROR_ASSERT(reduct, stream->readable, "descriptor %u is not readable", (unsigned int)descriptor);

    return reduct_io_stream_read(reduct, stream, buffer, count);
}

REDUCT_API size_t reduct_io_read_exact(reduct_t* reduct, reduct_io_descriptor_t descriptor, void* buffer, size_t count)
{
    assert(reduct != NULL);

    unsigned char* output = (unsigned char*)buffer;
    size_t total = 0;

    while (total < count)
    {
        const size_t read = reduct_io_read(reduct, descriptor, output + total, count - total);
        if (read == 0)
        {
            break;
        }

        total += read;
    }

    return total;
}

REDUCT_API char* reduct_io_read_all(reduct_t* reduct, reduct_io_descriptor_t descriptor, size_t hint, size_t limit,
    size_t* outLength)
{
    assert(reduct != NULL);
    assert(outLength != NULL);

    reduct_io_stream_t* stream = reduct_io_resolve(reduct, descriptor);
    REDUCT_ERROR_ASSERT(reduct, stream->readable, "descriptor %u is not readable", (unsigned int)descriptor);

    size_t capacity = hint > 0 ? hint : 0x1000;
    if (capacity > limit)
    {
        capacity = limit;
    }

    if (capacity == 0)
    {
        capacity = 1;
    }

    size_t length = 0;
    char* buffer = malloc(capacity);
    if (buffer == NULL)
    {
        REDUCT_ERROR_THROW(reduct, "out of memory");
    }

    reduct_error_t error = REDUCT_ERROR();
    REDUCT_ERROR_TRY(reduct, &error)
    {
        while (length < limit)
        {
            if (length == capacity)
            {
                size_t grown = capacity > limit / 2 ? limit : capacity * 2;
                if (grown == capacity)
                {
                    break;
                }

                char* resized = realloc(buffer, grown);
                if (resized == NULL)
                {
                    REDUCT_ERROR_THROW(reduct, "out of memory");
                }

                buffer = resized;
                capacity = grown;
            }

            const size_t read = reduct_io_stream_read(reduct, stream, buffer + length, capacity - length);
            if (read == 0)
            {
                break;
            }

            length += read;
        }
    }

    if (!REDUCT_ERROR_SUCCESS(&error))
    {
        free(buffer);
        reduct_error_push(reduct, &error);
        return NULL;
    }

    *outLength = length;
    return buffer;
}

REDUCT_API char* reduct_io_read_line(reduct_t* reduct, reduct_io_descriptor_t descriptor, size_t* outLength)
{
    assert(reduct != NULL);
    assert(outLength != NULL);

    reduct_io_stream_t* stream = reduct_io_resolve(reduct, descriptor);
    REDUCT_ERROR_ASSERT(reduct, stream->readable, "descriptor %u is not readable", (unsigned int)descriptor);

    size_t capacity = 0x80;
    size_t length = 0;
    bool any = false;
    char* line = malloc(capacity);
    if (line == NULL)
    {
        REDUCT_ERROR_THROW(reduct, "out of memory");
    }

    while (true)
    {
        if (!reduct_io_refill(reduct, stream))
        {
            break;
        }

        const unsigned char* start = stream->buffer + stream->offset;
        const unsigned char* newline = memchr(start, '\n', stream->buffered);
        const size_t take = newline != NULL ? (size_t)(newline - start) : stream->buffered;

        if (take > 0)
        {
            if (length > REDUCT_IO_MAX_SIZE - take)
            {
                free(line);
                REDUCT_ERROR_THROW(reduct, "the line is too long to read");
            }

            while (length + take > capacity)
            {
                capacity *= 2;
            }

            char* resized = realloc(line, capacity);
            if (resized == NULL)
            {
                free(line);
                REDUCT_ERROR_THROW(reduct, "out of memory");
            }

            line = resized;
            memcpy(line + length, start, take);
            length += take;
        }

        stream->offset += take;
        stream->buffered -= take;

        if (newline != NULL)
        {
            stream->offset++;
            stream->buffered--;
            any = true;
            break;
        }

        any = any || take > 0;
    }

    if (!any)
    {
        free(line);
        *outLength = 0;
        return NULL;
    }

    if (length > 0 && line[length - 1] == '\r')
    {
        length--;
    }

    *outLength = length;
    return line;
}

REDUCT_API void reduct_io_write(reduct_t* reduct, reduct_io_descriptor_t descriptor, const void* buffer, size_t count)
{
    assert(reduct != NULL);

    reduct_io_stream_t* stream = reduct_io_resolve(reduct, descriptor);
    REDUCT_ERROR_ASSERT(reduct, stream->writable, "descriptor %u is not writable", (unsigned int)descriptor);

    if (stream->buffered > 0)
    {
        if (fseek(stream->file, -(long)stream->buffered, SEEK_CUR) != 0)
        {
            const int error = errno;
            REDUCT_ERROR_THROW(reduct, "could not position descriptor %u: %s", (unsigned int)descriptor,
                strerror(error));
        }

        stream->offset = 0;
        stream->buffered = 0;
        stream->ended = false;
    }

    const unsigned char* data = (const unsigned char*)buffer;
    while (count > 0)
    {
        const size_t written = fwrite(data, 1, count, stream->file);
        if (written == 0)
        {
            const int error = errno;
            clearerr(stream->file);
            REDUCT_ERROR_THROW(reduct, "could not write to descriptor %u: %s", (unsigned int)descriptor,
                strerror(error));
        }

        data += written;
        count -= written;
    }
}

REDUCT_API void reduct_io_flush(reduct_t* reduct, reduct_io_descriptor_t descriptor)
{
    assert(reduct != NULL);

    reduct_io_stream_t* stream = reduct_io_resolve(reduct, descriptor);
    REDUCT_ERROR_ASSERT(reduct, stream->writable, "descriptor %u is not writable", (unsigned int)descriptor);

    if (fflush(stream->file) != 0)
    {
        const int error = errno;
        REDUCT_ERROR_THROW(reduct, "could not flush descriptor %u: %s", (unsigned int)descriptor, strerror(error));
    }
}

REDUCT_API uint64_t reduct_io_tell(reduct_t* reduct, reduct_io_descriptor_t descriptor)
{
    assert(reduct != NULL);

    reduct_io_stream_t* stream = reduct_io_resolve(reduct, descriptor);

    const long position = ftell(stream->file);
    if (position < 0)
    {
        const int error = errno;
        REDUCT_ERROR_THROW(reduct, "could not get the position of descriptor %u: %s", (unsigned int)descriptor,
            strerror(error));
    }

    return (uint64_t)position - stream->buffered;
}

REDUCT_API uint64_t reduct_io_seek(reduct_t* reduct, reduct_io_descriptor_t descriptor, uint64_t offset)
{
    assert(reduct != NULL);

    reduct_io_stream_t* stream = reduct_io_resolve(reduct, descriptor);

    if (offset > (uint64_t)LONG_MAX)
    {
        REDUCT_ERROR_THROW(reduct, "the offset is too large");
    }

    if (fseek(stream->file, (long)offset, SEEK_SET) != 0)
    {
        const int error = errno;
        REDUCT_ERROR_THROW(reduct, "could not seek descriptor %u: %s", (unsigned int)descriptor, strerror(error));
    }

    stream->offset = 0;
    stream->buffered = 0;
    stream->ended = false;
    return offset;
}

REDUCT_API bool reduct_io_metadata(reduct_t* reduct, const char* path, size_t length, reduct_io_metadata_t* metadata)
{
    assert(reduct != NULL);
    assert(metadata != NULL);

    reduct_io_path_t resolved;
    reduct_io_path_init(reduct, &resolved, path, length);

#if defined(_WIN32)
    struct _stat64 info;
    const int result = _stat64(resolved.data, &info);
#else
    struct stat info;
    const int result = stat(resolved.data, &info);
#endif

    if (result != 0)
    {
        const int error = errno;
        reduct_io_path_free(&resolved);

        if (error == ENOENT)
        {
            return false;
        }

        REDUCT_ERROR_THROW(reduct, "could not inspect '%.*s': %s", (int)length, path, strerror(error));
    }

    reduct_io_path_free(&resolved);

#if defined(_WIN32)
    metadata->kind = (info.st_mode & _S_IFDIR) != 0
        ? REDUCT_IO_KIND_DIRECTORY
        : ((info.st_mode & _S_IFREG) != 0 ? REDUCT_IO_KIND_FILE : REDUCT_IO_KIND_OTHER);
#else
    metadata->kind = S_ISDIR(info.st_mode) ? REDUCT_IO_KIND_DIRECTORY
                                           : (S_ISREG(info.st_mode) ? REDUCT_IO_KIND_FILE : REDUCT_IO_KIND_OTHER);
#endif

    metadata->size = (uint64_t)info.st_size;
    metadata->modified = (double)info.st_mtime;
    return true;
}

static int reduct_io_compare_names(const void* a, const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

REDUCT_API bool reduct_io_read_directory(reduct_t* reduct, const char* path, size_t length, char*** outNames,
    size_t* outCount)
{
    assert(reduct != NULL);
    assert(outNames != NULL);
    assert(outCount != NULL);

    reduct_io_path_t resolved;
    reduct_io_path_init(reduct, &resolved, path, length);

#if defined(_WIN32)
    char* pattern = malloc(strlen(resolved.data) + 3);
    if (pattern == NULL)
    {
        reduct_io_path_free(&resolved);
        REDUCT_ERROR_THROW(reduct, "out of memory");
    }

    sprintf(pattern, "%s\\*", resolved.data);
    WIN32_FIND_DATAA data = {0};
    HANDLE search = FindFirstFileA(pattern, &data);
    free(pattern);

    if (search == INVALID_HANDLE_VALUE)
    {
        const int error = (int)GetLastError();
        reduct_io_path_free(&resolved);

        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        {
            return false;
        }

        REDUCT_ERROR_THROW(reduct, "could not read '%.*s': %s", (int)length, path, strerror(errno));
    }

    reduct_io_path_free(&resolved);

    size_t count = 0;
    size_t capacity = 16;
    char** names = malloc(capacity * sizeof(*names));
    if (names == NULL)
    {
        FindClose(search);
        REDUCT_ERROR_THROW(reduct, "out of memory");
    }

    do
    {
        if (strcmp(data.cFileName, ".") == 0 || strcmp(data.cFileName, "..") == 0)
        {
            continue;
        }

        if (count == capacity)
        {
            capacity *= 2;
            char** resized = realloc(names, capacity * sizeof(*names));
            if (resized == NULL)
            {
                FindClose(search);
                reduct_io_free_directory(names, count);
                REDUCT_ERROR_THROW(reduct, "out of memory");
            }

            names = resized;
        }

        names[count] = reduct_io_strdup(data.cFileName);
        if (names[count] == NULL)
        {
            FindClose(search);
            reduct_io_free_directory(names, count);
            REDUCT_ERROR_THROW(reduct, "out of memory");
        }

        count++;
    } while (FindNextFileA(search, &data) != 0);

    FindClose(search);
#else
    DIR* directory = opendir(resolved.data);
    if (directory == NULL)
    {
        const int error = errno;
        reduct_io_path_free(&resolved);

        if (error == ENOENT)
        {
            return false;
        }

        REDUCT_ERROR_THROW(reduct, "could not read '%.*s': %s", (int)length, path, strerror(error));
    }

    reduct_io_path_free(&resolved);

    size_t count = 0;
    size_t capacity = 16;
    char** names = malloc(capacity * sizeof(*names));
    if (names == NULL)
    {
        closedir(directory);
        REDUCT_ERROR_THROW(reduct, "out of memory");
    }

    const struct dirent* entry;
    while ((entry = readdir(directory)) != NULL)
    {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
        {
            continue;
        }

        if (count == capacity)
        {
            capacity *= 2;
            char** resized = realloc(names, capacity * sizeof(*names));
            if (resized == NULL)
            {
                closedir(directory);
                reduct_io_free_directory(names, count);
                REDUCT_ERROR_THROW(reduct, "out of memory");
            }

            names = resized;
        }

        names[count] = reduct_io_strdup(entry->d_name);
        if (names[count] == NULL)
        {
            closedir(directory);
            reduct_io_free_directory(names, count);
            REDUCT_ERROR_THROW(reduct, "out of memory");
        }

        count++;
    }

    closedir(directory);
#endif

    if (count > 1)
    {
        qsort(names, count, sizeof(*names), reduct_io_compare_names);
    }

    *outNames = names;
    *outCount = count;
    return true;
}

REDUCT_API void reduct_io_free_directory(char** names, size_t count)
{
    if (names == NULL)
    {
        return;
    }

    for (size_t i = 0; i < count; i++)
    {
        free(names[i]);
    }

    free(names);
}

REDUCT_API void reduct_io_remove(reduct_t* reduct, const char* path, size_t length)
{
    assert(reduct != NULL);

    reduct_io_path_t resolved;
    reduct_io_path_init(reduct, &resolved, path, length);

#if defined(_WIN32)
    struct _stat64 info;
    const int result = _stat64(resolved.data, &info) == 0 && (info.st_mode & _S_IFDIR) != 0 ? _rmdir(resolved.data)
                                                                                            : remove(resolved.data);
#else
    const int result = remove(resolved.data);
#endif

    if (result != 0)
    {
        const int error = errno;
        reduct_io_path_free(&resolved);
        REDUCT_ERROR_THROW(reduct, "could not remove '%.*s': %s", (int)length, path, strerror(error));
    }

    reduct_io_path_free(&resolved);
}

REDUCT_API void reduct_io_rename(reduct_t* reduct, const char* from, size_t fromLength, const char* to, size_t toLength)
{
    assert(reduct != NULL);

    reduct_io_path_t resolvedFrom;
    reduct_io_path_init(reduct, &resolvedFrom, from, fromLength);

    reduct_io_path_t resolvedTo;
    reduct_io_path_init(reduct, &resolvedTo, to, toLength);

    if (rename(resolvedFrom.data, resolvedTo.data) != 0)
    {
        const int error = errno;
        reduct_io_path_free(&resolvedFrom);
        reduct_io_path_free(&resolvedTo);
        REDUCT_ERROR_THROW(reduct, "could not rename '%.*s' to '%.*s': %s", (int)fromLength, from, (int)toLength, to,
            strerror(error));
    }

    reduct_io_path_free(&resolvedFrom);
    reduct_io_path_free(&resolvedTo);
}

REDUCT_API void reduct_io_create_directory(reduct_t* reduct, const char* path, size_t length)
{
    assert(reduct != NULL);

    reduct_io_path_t resolved;
    reduct_io_path_init(reduct, &resolved, path, length);

#if defined(_WIN32)
    const int result = _mkdir(resolved.data);
#else
    const int result = mkdir(resolved.data, 0777);
#endif

    if (result != 0)
    {
        const int error = errno;
        reduct_io_path_free(&resolved);
        REDUCT_ERROR_THROW(reduct, "could not create '%.*s': %s", (int)length, path, strerror(error));
    }

    reduct_io_path_free(&resolved);
}

REDUCT_API char* reduct_io_get_working_directory(reduct_t* reduct)
{
    assert(reduct != NULL);

    size_t capacity = 256;

    while (true)
    {
        char* buffer = malloc(capacity);
        if (buffer == NULL)
        {
            REDUCT_ERROR_THROW(reduct, "out of memory");
        }

#if defined(_WIN32)
        const bool success = _getcwd(buffer, (int)capacity) != NULL;
#else
        const bool success = getcwd(buffer, capacity) != NULL;
#endif

        if (success)
        {
            return buffer;
        }

        const int error = errno;
        free(buffer);

        if (error != ERANGE)
        {
            REDUCT_ERROR_THROW(reduct, "could not get the working directory: %s", strerror(error));
        }

        if (capacity > 0x10000)
        {
            REDUCT_ERROR_THROW(reduct, "the working directory is too long");
        }

        capacity *= 2;
    }
}

REDUCT_API void reduct_io_set_working_directory(reduct_t* reduct, const char* path, size_t length)
{
    assert(reduct != NULL);

    reduct_io_path_t resolved;
    reduct_io_path_init(reduct, &resolved, path, length);

#if defined(_WIN32)
    const int result = _chdir(resolved.data);
#else
    const int result = chdir(resolved.data);
#endif

    if (result != 0)
    {
        const int error = errno;
        reduct_io_path_free(&resolved);
        REDUCT_ERROR_THROW(reduct, "could not enter '%.*s': %s", (int)length, path, strerror(error));
    }

    reduct_io_path_free(&resolved);
}

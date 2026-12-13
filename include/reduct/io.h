#ifndef REDUCT_IO_H
#define REDUCT_IO_H 1

#include <reduct/defs.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct reduct;

/**
 * @file io.h
 * @brief Files, streams and directories.
 * @defgroup io IO
 *
 * The I/O system provides wrappers around the C I/O api.
 *
 * ## I/O Descriptors
 *
 * I/O descriptors are numbers, similar to POSIX file descriptors, that are used to uniquely identify an open file with
 * the first 3 descriptors reserved for the standard descriptors.
 *
 * @{
 */

/**
 * @brief The I/O descriptor type.
 */
typedef uint32_t reduct_io_descriptor_t;

#define REDUCT_IO_DESCRIPTOR_STDIN ((reduct_io_descriptor_t)0)  ///< The standard input stream.
#define REDUCT_IO_DESCRIPTOR_STDOUT ((reduct_io_descriptor_t)1) ///< The standard output stream.
#define REDUCT_IO_DESCRIPTOR_STDERR ((reduct_io_descriptor_t)2) ///< The standard error stream.

#define REDUCT_IO_DESCRIPTOR_RESERVED 3     ///< The number of descriptors reserved by the standard streams.
#define REDUCT_IO_DESCRIPTOR_MAX UINT32_MAX ///< The largest descriptor value.
#define REDUCT_IO_STREAM_BUFFER 4096        ///< The size of the read buffer of a stream.
#define REDUCT_IO_MAX_SIZE UINT32_MAX       ///< The largest number of bytes that can be held in a single value.

/**
 * @brief The mode a stream is opened with.
 * @enum reduct_io_mode_t
 */
typedef enum
{
    REDUCT_IO_MODE_READ,
    REDUCT_IO_MODE_WRITE,
    REDUCT_IO_MODE_APPEND,
    REDUCT_IO_MODE_READ_UPDATE,
    REDUCT_IO_MODE_WRITE_UPDATE,
    REDUCT_IO_MODE_APPEND_UPDATE,
} reduct_io_mode_t;

/**
 * @brief The kind of an entry in the file system.
 * @enum reduct_io_kind_t
 */
typedef enum
{
    REDUCT_IO_KIND_FILE,
    REDUCT_IO_KIND_DIRECTORY,
    REDUCT_IO_KIND_OTHER,
} reduct_io_kind_t;

/**
 * @brief I/O filesystem entry metadata structure.
 * @struct reduct_io_metadata_t
 */
typedef struct reduct_io_metadata
{
    reduct_io_kind_t kind;
    uint64_t size;
    double modified;
} reduct_io_metadata_t;

struct reduct_io_stream;

/**
 * @brief Global I/O state structure.
 */
typedef struct reduct_io_global
{
    struct reduct_io_stream** streams; ///< The open streams, indexed by descriptor, `NULL` where a slot is unused.
    size_t count;                      ///< The number of slots scanned for a free descriptor.
    size_t capacity;                   ///< The number of slots allocated.
} reduct_io_global_t;

/**
 * @brief Initialize a global I/O state.
 *
 * @param global Pointer to the state to initialize.
 */
REDUCT_API void reduct_io_global_init(reduct_io_global_t* global);

/**
 * @brief Deinitialize a global I/O state.
 *
 * @param global Pointer to the state to deinitialize.
 */
REDUCT_API void reduct_io_global_deinit(reduct_io_global_t* global);

/**
 * @brief Open a stream.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param path The path of the file to open, not `NULL` terminated.
 * @param length The length of the path.
 * @param mode The mode to open the file with.
 * @return The descriptor of the new stream.
 */
REDUCT_API reduct_io_descriptor_t reduct_io_open(struct reduct* reduct, const char* path, size_t length,
    reduct_io_mode_t mode);

/**
 * @brief Close a stream and release its descriptor.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param descriptor The descriptor of the stream to close.
 */
REDUCT_API void reduct_io_close(struct reduct* reduct, reduct_io_descriptor_t descriptor);

/**
 * @brief Read at most `count` bytes from a stream.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param descriptor The descriptor of the stream to read from.
 * @param buffer The buffer to read into.
 * @param count The maximum number of bytes to read.
 * @return The number of bytes read, zero at the end of the stream.
 */
REDUCT_API size_t reduct_io_read(struct reduct* reduct, reduct_io_descriptor_t descriptor, void* buffer, size_t count);

/**
 * @brief Read exactly `count` bytes from a stream, unless it ends first.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param descriptor The descriptor of the stream to read from.
 * @param buffer The buffer to read into.
 * @param count The number of bytes to read.
 * @return The number of bytes read, less than `count` only at the end of the stream.
 */
REDUCT_API size_t reduct_io_read_exact(struct reduct* reduct, reduct_io_descriptor_t descriptor, void* buffer,
    size_t count);

/**
 * @brief Read a stream to its end.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param descriptor The descriptor of the stream to read from.
 * @param hint The expected number of bytes, used to size the allocation, zero if it is not known.
 * @param limit The maximum number of bytes to read, the rest of the stream is left unread.
 * @param outLength Pointer to store the number of bytes read.
 * @return A newly allocated buffer with the contents of the stream, freed by the caller with `free`.
 */
REDUCT_API char* reduct_io_read_all(struct reduct* reduct, reduct_io_descriptor_t descriptor, size_t hint, size_t limit,
    size_t* outLength);

/**
 * @brief Read one line from a stream.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param descriptor The descriptor of the stream to read from.
 * @param outLength Pointer to store the length of the line.
 * @return A newly allocated line, freed by the caller with `free`, or `NULL` at the end of the stream.
 */
REDUCT_API char* reduct_io_read_line(struct reduct* reduct, reduct_io_descriptor_t descriptor, size_t* outLength);

/**
 * @brief Write to a stream, until every byte has been written.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param descriptor The descriptor of the stream to write to.
 * @param buffer The bytes to write.
 * @param count The number of bytes to write.
 */
REDUCT_API void reduct_io_write(struct reduct* reduct, reduct_io_descriptor_t descriptor, const void* buffer,
    size_t count);

/**
 * @brief Flush the buffered output of a stream.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param descriptor The descriptor of the stream to flush.
 */
REDUCT_API void reduct_io_flush(struct reduct* reduct, reduct_io_descriptor_t descriptor);

/**
 * @brief Get the position of a stream.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param descriptor The descriptor of the stream to query.
 * @return The position of the stream in bytes.
 */
REDUCT_API uint64_t reduct_io_tell(struct reduct* reduct, reduct_io_descriptor_t descriptor);

/**
 * @brief Move a stream to an absolute position.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param descriptor The descriptor of the stream to move.
 * @param offset The offset in bytes of the next byte to read or write.
 * @return The new position of the stream in bytes.
 */
REDUCT_API uint64_t reduct_io_seek(struct reduct* reduct, reduct_io_descriptor_t descriptor, uint64_t offset);

/**
 * @brief Look up what is known about a path.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param path The path to look up, not `NULL` terminated.
 * @param length The length of the path.
 * @param metadata Pointer to store the metadata of the path.
 * @return `true` if the path exists, `false` if it does not.
 */
REDUCT_API bool reduct_io_metadata(struct reduct* reduct, const char* path, size_t length,
    reduct_io_metadata_t* metadata);

/**
 * @brief Read the names of the entries of a directory, sorted and without the current and parent directories.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param path The path of the directory to read, not `NULL` terminated.
 * @param length The length of the path.
 * @param outNames Pointer to store the names, each one `NULL` terminated and allocated separately.
 * @param outCount Pointer to store the number of names.
 * @return `true` if the directory exists, `false` if it does not.
 */
REDUCT_API bool reduct_io_read_directory(struct reduct* reduct, const char* path, size_t length, char*** outNames,
    size_t* outCount);

/**
 * @brief Free the names read by `reduct_io_read_directory`.
 *
 * @param names The names to free.
 * @param count The number of names.
 */
REDUCT_API void reduct_io_free_directory(char** names, size_t count);

/**
 * @brief Remove a file or an empty directory.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param path The path to remove, not `NULL` terminated.
 * @param length The length of the path.
 */
REDUCT_API void reduct_io_remove(struct reduct* reduct, const char* path, size_t length);

/**
 * @brief Move or rename a file or directory.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param from The path to move, not `NULL` terminated.
 * @param fromLength The length of the source path.
 * @param to The path to move it to, not `NULL` terminated.
 * @param toLength The length of the destination path.
 */
REDUCT_API void reduct_io_rename(struct reduct* reduct, const char* from, size_t fromLength, const char* to,
    size_t toLength);

/**
 * @brief Create a directory.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param path The path of the directory to create, not `NULL` terminated.
 * @param length The length of the path.
 */
REDUCT_API void reduct_io_create_directory(struct reduct* reduct, const char* path, size_t length);

/**
 * @brief Get the working directory of the process.
 *
 * @param reduct Pointer to the Reduct structure.
 * @return A newly allocated, `NULL` terminated path, freed by the caller with `free`.
 */
REDUCT_API char* reduct_io_get_working_directory(struct reduct* reduct);

/**
 * @brief Set the working directory of the process.
 *
 * @param reduct Pointer to the Reduct structure.
 * @param path The path of the new working directory, not `NULL` terminated.
 * @param length The length of the path.
 */
REDUCT_API void reduct_io_set_working_directory(struct reduct* reduct, const char* path, size_t length);

/** @} */

#endif

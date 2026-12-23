/// @file
/// @brief System calls and raw memory.

#ifndef SLANG_RUNTIME_RT_OS_H
#define SLANG_RUNTIME_RT_OS_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Opens or creates a file descriptor with POSIX flags and mode.
/// @param path UTF-8 path bytes (need not be NUL-terminated).
/// @param path_len Byte length of @p path.
/// @param flags Bitflags (`1` = Read, `2` = Write, `4` = Create, `8` = Truncate, `16` = Append,
/// `32` = Exclusive).
/// @param mode POSIX permission bits used when creating.
/// @return Non-negative file descriptor on success, or `-errno` on failure.
int32_t slang_rt_os_open(const char* path, int64_t path_len, int32_t flags, uint32_t mode);

/// @brief Closes an open file descriptor.
/// @param fd File descriptor.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_close(int32_t fd);

/// @brief What an error of the system means, numbered the same on every system.
/// @param error The system's number, not negated.
/// @return 1 not found, 2 not permitted, 3 exists already, 4 would block, 5 broken pipe, 6 invalid
///         argument, or 0 for all others.
int32_t slang_rt_os_error_kind(int32_t error);

/// @brief Reads up to @p len bytes from @p fd into @p buf.
/// @param fd File descriptor.
/// @param buf Destination buffer.
/// @param len Maximum bytes to read.
/// @return Non-negative byte count on success (`0` = EOF), or `-errno` on failure.
int64_t slang_rt_os_read(int32_t fd, uint8_t* buf, int64_t len) SLANG_ACCESS(write_only, 2, 3);

/// @brief Writes up to @p len bytes from @p buf to @p fd.
/// @param fd File descriptor.
/// @param buf Source buffer.
/// @param len Byte count to write.
/// @return Non-negative byte count written on success, or `-errno` on failure.
int64_t slang_rt_os_write(int32_t fd, const uint8_t* buf, int64_t len)
    SLANG_ACCESS(read_only, 2, 3);

/// @brief Positional read at @p offset without changing the file offset.
/// @param fd File descriptor.
/// @param buf Destination buffer.
/// @param len Maximum bytes to read.
/// @param offset Byte offset in file.
/// @return Non-negative byte count on success, or `-errno` on failure.
int64_t slang_rt_os_pread(int32_t fd, uint8_t* buf, int64_t len, int64_t offset)
    SLANG_ACCESS(write_only, 2, 3);

/// @brief Positional write at @p offset without changing the file offset.
/// @param fd File descriptor.
/// @param buf Source buffer.
/// @param len Byte count to write.
/// @param offset Byte offset in file.
/// @return Non-negative byte count written on success, or `-errno` on failure.
int64_t slang_rt_os_pwrite(int32_t fd, const uint8_t* buf, int64_t len, int64_t offset)
    SLANG_ACCESS(read_only, 2, 3);

/// @brief Repositions the file offset of @p fd.
/// @param fd File descriptor.
/// @param offset Signed byte offset.
/// @param whence `0` = `SEEK_SET`, `1` = `SEEK_CUR`, `2` = `SEEK_END`.
/// @return Resulting offset on success, or `-errno` on failure.
int64_t slang_rt_os_lseek(int32_t fd, int64_t offset, int32_t whence);

/// @brief Truncates or extends the file referred to by @p fd to @p length bytes.
/// @param fd File descriptor.
/// @param length Target byte length.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_ftruncate(int32_t fd, int64_t length);

/// @brief Flushes the data and metadata of @p fd to the storage device.
/// @param fd File descriptor.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_fsync(int32_t fd);

/// @brief Atomically renames @p old_p to @p new_p.
/// @param old_p Source path bytes.
/// @param old_len Byte length of @p old_p.
/// @param new_p Destination path bytes.
/// @param new_len Byte length of @p new_p.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_rename(const char* old_p, int64_t old_len, const char* new_p, int64_t new_len);

/// @brief Unlinks (deletes) a file at @p path.
/// @param path Path bytes.
/// @param path_len Byte length of @p path.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_unlink(const char* path, int64_t path_len);

/// @brief Creates a directory at @p path with @p mode permissions.
/// @param path Path bytes.
/// @param path_len Byte length of @p path.
/// @param mode POSIX permission bits.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_mkdir(const char* path, int64_t path_len, uint32_t mode);

/// @brief Removes an empty directory at @p path.
/// @param path Path bytes.
/// @param path_len Byte length of @p path.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_rmdir(const char* path, int64_t path_len);

/// @brief Changes POSIX permission bits on @p path.
/// @param path Path bytes.
/// @param path_len Byte length of @p path.
/// @param mode POSIX permission bits.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_chmod(const char* path, int64_t path_len, uint32_t mode);

/// @brief Changes POSIX permission bits on open file descriptor @p fd.
/// @param fd File descriptor.
/// @param mode POSIX permission bits.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_fchmod(int32_t fd, uint32_t mode);

/// @brief Queries file metadata for @p path.
/// @param path Path bytes.
/// @param path_len Byte length of @p path.
/// @param out_size Optional output for file size in bytes.
/// @param out_mode Optional output for POSIX mode bits.
/// @param out_kind Optional output (`1` directory, `2` regular file, `0` other).
/// @param out_mtime_ns Optional output for the modification time in nanoseconds since the Unix
///        epoch.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_stat(const char* path, int64_t path_len, int64_t* out_size, uint32_t* out_mode,
                         int32_t* out_kind, int64_t* out_mtime_ns);

/// @brief Queries file metadata for open file descriptor @p fd.
/// @param fd File descriptor.
/// @param out_size Optional output for file size in bytes.
/// @param out_mode Optional output for POSIX mode bits.
/// @param out_kind Optional output (`1` directory, `2` regular file, `0` other).
/// @param out_mtime_ns Optional output for the modification time in nanoseconds since the Unix
///        epoch.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_fstat(int32_t fd, int64_t* out_size, uint32_t* out_mode, int32_t* out_kind,
                          int64_t* out_mtime_ns);

/// @brief Copies an environment variable value into caller-provided @p buf.
/// @param name Environment variable name bytes.
/// @param name_len Byte length of @p name.
/// @param buf Destination buffer.
/// @param cap Capacity of @p buf in bytes.
/// @return Value byte length on success, or `-1` if unset.
int64_t slang_rt_os_getenv_buf(const char* name, int64_t name_len, uint8_t* buf, int64_t cap);

/// @brief Copies the current working directory into caller-provided @p buf.
/// @param buf Destination buffer.
/// @param cap Capacity of @p buf in bytes.
/// @return Byte length of path on success, or `-errno` on failure.
int64_t slang_rt_os_getcwd(uint8_t* buf, int64_t cap) SLANG_ACCESS(write_only, 1, 2);

/// @brief Fills @p buf with @p len cryptographically secure random bytes.
/// @param buf Destination buffer.
/// @param len Byte count.
/// @return Bytes written on success, or `-errno` on failure.
int64_t slang_rt_os_getrandom(uint8_t* buf, int64_t len) SLANG_ACCESS(write_only, 1, 2);

/// @brief Maps the first @p len bytes of the open file @p fd, read only and private.
/// @param fd An open file descriptor; it may be closed afterwards.
/// @param len Byte count, more than 0.
/// @param out Receives the address of the bytes.
/// @return 0 on success, or `-errno` on failure.
int32_t slang_rt_os_map(int32_t fd, int64_t len, void** out);

/// @brief Unmaps what slang_rt_os_map() mapped.
/// @param at The address it gave.
/// @param len The byte count it was given.
/// @return 0 on success, or `-errno` on failure.
int32_t slang_rt_os_unmap(void* at, int64_t len);

/// @brief Returns monotonic clock timestamp in nanoseconds.
/// @return Monotonic nanoseconds since an arbitrary epoch.
int64_t slang_rt_os_clock_ns(void);

/// @brief Returns the time of the world clock, which may jump when it is set.
/// @return Nanoseconds since 1970-01-01 00:00:00 UTC, leap seconds not counted.
int64_t slang_rt_os_wall_ns(void);

/// @brief Returns the processor time that all threads of the process used.
/// @param out_user Gets the time spent in the program, in nanoseconds.
/// @param out_system Gets the time spent in the system for it, in nanoseconds.
void slang_rt_os_cpu_time(int64_t* out_user, int64_t* out_system);

/// @brief Allocates @p size bytes on the C heap (profile-tracked when `--profile=alloc`).
/// @param size Byte count (`>= 1`).
/// @param align Power of two that the address has to be a multiple of: `align_of` of what goes in.
/// @return Newly allocated, zeroed memory. Without any left the program stops (`RT0003`).
void* slang_rt_mem_alloc(int64_t size, uint64_t align) SLANG_ALLOC_SIZE(1);

/// @brief Reallocates @p ptr to @p new_size bytes.
/// @param ptr Existing heap pointer (or `NULL`).
/// @param old_size Size it was allocated with.
/// @param new_size Target byte size.
/// @param align The alignment it was allocated with.
/// @return Reallocated pointer; bytes after @p old_size hold anything. Without memory left the
///         program stops (`RT0003`).
void* slang_rt_mem_realloc(void* ptr, uint64_t old_size, int64_t new_size, uint64_t align)
    SLANG_ALLOC_SIZE(3);

/// @brief Frees a pointer previously returned by slang_rt_mem_alloc() / slang_rt_mem_realloc().
/// @param ptr Heap pointer (`NULL`-safe).
void slang_rt_mem_free(void* ptr);

/// @brief Copies @p n non-overlapping bytes from @p src to @p dst.
/// @param dst Destination pointer.
/// @param src Source pointer.
/// @param n Byte count.
void slang_rt_mem_copy(void* dst, const void* src, int64_t n) SLANG_ACCESS(write_only, 1, 3)
SLANG_ACCESS(read_only, 2, 3);

/// @brief Copies @p n potentially overlapping bytes from @p src to @p dst.
/// @param dst Destination pointer.
/// @param src Source pointer.
/// @param n Byte count.
void slang_rt_mem_move(void* dst, const void* src, int64_t n) SLANG_ACCESS(write_only, 1, 3)
SLANG_ACCESS(read_only, 2, 3);

/// @brief Fills @p n bytes at @p dst with byte value @p val.
/// @param dst Destination pointer.
/// @param val Fill byte value.
/// @param n Byte count.
void slang_rt_mem_set(void* dst, int32_t val, int64_t n) SLANG_ACCESS(write_only, 1, 3);

/// @brief Compares @p n bytes at @p a and @p b lexicographically.
/// @param a First buffer.
/// @param b Second buffer.
/// @param n Byte count.
/// @return `< 0`, `0`, or `> 0`.
int32_t slang_rt_mem_cmp(const void* a, const void* b, int64_t n) SLANG_ACCESS(read_only, 1, 3)
SLANG_ACCESS(read_only, 2, 3);

/// @brief Returns the number that the hashes of this process start from.
///
/// It is random, so that nobody can choose keys in advance that all fall together.
/// @return The same number at each call.
uint64_t slang_rt_hash_seed(void);

/// @brief Hashes @p len bytes at @p ptr with 64-bit FNV-1a.
/// @param start Hash of what comes before, or a seed.
/// @param ptr Bytes to hash.
/// @param len Byte count.
/// @return Hash value.
uint64_t slang_rt_hash_bytes(uint64_t start, const char* ptr, int64_t len)
    SLANG_ACCESS(read_only, 2, 3);

/// @brief Orders two strings byte by byte; a prefix sorts before the longer string.
/// @param a Bytes of the first string.
/// @param a_len Byte length of @p a.
/// @param b Bytes of the second string.
/// @param b_len Byte length of @p b.
/// @return Negative, zero, or positive as @p a is less than, equal to, or greater than @p b.
int32_t slang_rt_str_cmp(const char* a, int64_t a_len, const char* b, int64_t b_len);

/// @brief Records process CLI arguments for `std.env.args()`.
/// @param argc Argument count.
/// @param argv Null-terminated argument string array.
void slang_rt_set_args(int32_t argc, const char* const* argv);

/// @brief Returns the number of recorded CLI arguments.
/// @return Argument count (`>= 0`).
int64_t slang_rt_args_count(void);

/// @brief Finds a CLI argument.
/// @param index Its place, from 0 for the name of the program.
/// @param out Receives its text, which stays as long as the program; empty if there are fewer.
void slang_rt_arg_at(int64_t index, SlangStr* out);

/// @brief Queries whether the running CPU supports a named canonical feature (cached once per
/// process).
/// @param name Canonical feature name bytes (e.g. `"aes"`, `"pclmul"`, `"avx2"`, `"neon"`).
/// @param len Byte length of @p name.
/// @return `1` if the host CPU supports the feature, `0` otherwise.
int32_t slang_rt_cpu_has(const char* name, int64_t len) SLANG_ACCESS(read_only, 1, 2);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_OS_H

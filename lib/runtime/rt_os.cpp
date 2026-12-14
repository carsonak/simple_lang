/// @file
/// @brief Thin POSIX OS syscall and raw memory shims for `std.fs`, `std.env`, and `std.collections`.

#include "slang/runtime/runtime_abi.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <string>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

std::string to_cstr(const char* p, int64_t len)
{
    if (p == nullptr || len <= 0)
        return {};
    return std::string(p, static_cast<size_t>(len));
}

int32_t ret_errno(ssize_t rc) noexcept
{
    if (rc < 0)
        return -errno;
    return static_cast<int32_t>(rc);
}

} // namespace

/// @cond
extern "C" {

int32_t slang_rt_os_open(const char* path, int64_t path_len, int32_t flags,
                         uint32_t mode)
{
    const std::string p = to_cstr(path, path_len);
    const bool rd = (flags & 1) != 0;
    const bool wr = (flags & 2) != 0;
    int oflags = O_CLOEXEC;
    if (rd && wr)
        oflags |= O_RDWR;
    else if (wr)
        oflags |= O_WRONLY;
    else
        oflags |= O_RDONLY;
    if ((flags & 4) != 0)
        oflags |= O_CREAT;
    if ((flags & 8) != 0)
        oflags |= O_TRUNC;
    if ((flags & 16) != 0)
        oflags |= O_APPEND;
    if ((flags & 32) != 0)
        oflags |= O_EXCL;

    const int fd = ::open(p.c_str(), oflags, static_cast<mode_t>(mode));
    return fd < 0 ? -errno : fd;
}

int32_t slang_rt_os_close(int32_t fd)
{
    return ::close(fd) < 0 ? -errno : 0;
}

int64_t slang_rt_os_read(int32_t fd, uint8_t* buf, int64_t len)
{
    if (len <= 0)
        return 0;
    const ssize_t n = ::read(fd, buf, static_cast<size_t>(len));
    return n < 0 ? -errno : static_cast<int64_t>(n);
}

int64_t slang_rt_os_write(int32_t fd, const uint8_t* buf, int64_t len)
{
    if (len <= 0)
        return 0;
    const ssize_t n = ::write(fd, buf, static_cast<size_t>(len));
    return n < 0 ? -errno : static_cast<int64_t>(n);
}

int64_t slang_rt_os_pread(int32_t fd, uint8_t* buf, int64_t len, int64_t offset)
{
    if (len <= 0)
        return 0;
    const ssize_t n =
        ::pread(fd, buf, static_cast<size_t>(len), static_cast<off_t>(offset));
    return n < 0 ? -errno : static_cast<int64_t>(n);
}

int64_t slang_rt_os_pwrite(int32_t fd, const uint8_t* buf, int64_t len,
                           int64_t offset)
{
    if (len <= 0)
        return 0;
    const ssize_t n = ::pwrite(fd, buf, static_cast<size_t>(len),
                               static_cast<off_t>(offset));
    return n < 0 ? -errno : static_cast<int64_t>(n);
}

int64_t slang_rt_os_lseek(int32_t fd, int64_t offset, int32_t whence)
{
    int w = SEEK_SET;
    if (whence == 1)
        w = SEEK_CUR;
    else if (whence == 2)
        w = SEEK_END;
    const off_t pos = ::lseek(fd, static_cast<off_t>(offset), w);
    return pos < 0 ? -errno : static_cast<int64_t>(pos);
}

int32_t slang_rt_os_ftruncate(int32_t fd, int64_t length)
{
    return ::ftruncate(fd, static_cast<off_t>(length)) < 0 ? -errno : 0;
}

int32_t slang_rt_os_rename(const char* old_p, int64_t old_len,
                           const char* new_p, int64_t new_len)
{
    const std::string op = to_cstr(old_p, old_len);
    const std::string np = to_cstr(new_p, new_len);
    return ret_errno(::rename(op.c_str(), np.c_str()));
}

int32_t slang_rt_os_unlink(const char* path, int64_t path_len)
{
    const std::string p = to_cstr(path, path_len);
    return ret_errno(::unlink(p.c_str()));
}

int32_t slang_rt_os_mkdir(const char* path, int64_t path_len, uint32_t mode)
{
    const std::string p = to_cstr(path, path_len);
    return ret_errno(::mkdir(p.c_str(), static_cast<mode_t>(mode)));
}

int32_t slang_rt_os_rmdir(const char* path, int64_t path_len)
{
    const std::string p = to_cstr(path, path_len);
    return ret_errno(::rmdir(p.c_str()));
}

int32_t slang_rt_os_chmod(const char* path, int64_t path_len, uint32_t mode)
{
    const std::string p = to_cstr(path, path_len);
    return ret_errno(::chmod(p.c_str(), static_cast<mode_t>(mode)));
}

int32_t slang_rt_os_fchmod(int32_t fd, uint32_t mode)
{
    return ret_errno(::fchmod(fd, static_cast<mode_t>(mode)));
}

int32_t slang_rt_os_stat(const char* path, int64_t path_len, int64_t* out_size,
                         uint32_t* out_mode, int32_t* out_is_dir)
{
    const std::string p = to_cstr(path, path_len);
    struct stat st {};
    if (::stat(p.c_str(), &st) < 0)
        return -errno;
    if (out_size != nullptr)
        *out_size = static_cast<int64_t>(st.st_size);
    if (out_mode != nullptr)
        *out_mode = static_cast<uint32_t>(st.st_mode & 07777U);
    if (out_is_dir != nullptr)
        *out_is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
    return 0;
}

int32_t slang_rt_os_fstat(int32_t fd, int64_t* out_size, uint32_t* out_mode,
                          int32_t* out_is_dir)
{
    struct stat st {};
    if (::fstat(fd, &st) < 0)
        return -errno;
    if (out_size != nullptr)
        *out_size = static_cast<int64_t>(st.st_size);
    if (out_mode != nullptr)
        *out_mode = static_cast<uint32_t>(st.st_mode & 07777U);
    if (out_is_dir != nullptr)
        *out_is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
    return 0;
}

int64_t slang_rt_os_getenv_buf(const char* name, int64_t name_len, uint8_t* buf,
                               int64_t cap)
{
    const std::string key = to_cstr(name, name_len);
    const char* val = std::getenv(key.c_str());
    if (val == nullptr)
        return -1;
    const size_t vlen = std::strlen(val);
    if (buf != nullptr && cap > 0) {
        const size_t n =
            vlen < static_cast<size_t>(cap) ? vlen : static_cast<size_t>(cap);
        std::memcpy(buf, val, n);
    }
    return static_cast<int64_t>(vlen);
}

int64_t slang_rt_os_getcwd(uint8_t* buf, int64_t cap)
{
    if (buf == nullptr || cap <= 0)
        return -EINVAL;
    if (::getcwd(reinterpret_cast<char*>(buf), static_cast<size_t>(cap)) ==
        nullptr) {
        return -errno;
    }
    return static_cast<int64_t>(std::strlen(reinterpret_cast<const char*>(buf)));
}

int64_t slang_rt_os_getrandom(uint8_t* buf, int64_t len)
{
    if (len <= 0)
        return 0;
    int64_t off = 0;
    while (off < len) {
        const ssize_t n =
            ::getrandom(buf + off, static_cast<size_t>(len - off), 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -errno;
        }
        off += n;
    }
    return off;
}

int64_t slang_rt_os_clock_ns(void)
{
    struct timespec ts {};
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL +
           static_cast<int64_t>(ts.tv_nsec);
}

void* slang_rt_mem_alloc(int64_t size)
{
    const size_t sz = size > 0 ? static_cast<size_t>(size) : 1U;
    slang_rt_profile_record_alloc(sz);
    return std::calloc(1U, sz);
}

void* slang_rt_mem_realloc(void* ptr, int64_t new_size)
{
    const size_t sz = new_size > 0 ? static_cast<size_t>(new_size) : 1U;
    slang_rt_profile_record_alloc(sz);
    return std::realloc(ptr, sz);
}

void slang_rt_mem_free(void* ptr) { std::free(ptr); }

void slang_rt_mem_copy(void* dst, const void* src, int64_t n)
{
    if (n > 0 && dst != nullptr && src != nullptr)
        std::memcpy(dst, src, static_cast<size_t>(n));
}

void slang_rt_mem_move(void* dst, const void* src, int64_t n)
{
    if (n > 0 && dst != nullptr && src != nullptr)
        std::memmove(dst, src, static_cast<size_t>(n));
}

void slang_rt_mem_set(void* dst, int32_t val, int64_t n)
{
    if (n > 0 && dst != nullptr)
        std::memset(dst, val, static_cast<size_t>(n));
}

int32_t slang_rt_str_cmp(const char* a, int64_t a_len, const char* b,
                         int64_t b_len)
{
    const int32_t head = slang_rt_mem_cmp(a, b, a_len < b_len ? a_len : b_len);
    if (head != 0)
        return head;
    return a_len < b_len ? -1 : (a_len > b_len ? 1 : 0);
}

int32_t slang_rt_mem_cmp(const void* a, const void* b, int64_t n)
{
    if (n <= 0)
        return 0;
    return std::memcmp(a, b, static_cast<size_t>(n));
}

} // extern "C"
/// @endcond

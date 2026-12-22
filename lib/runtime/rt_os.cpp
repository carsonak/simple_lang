/// @file
/// @brief Thin POSIX OS syscall and raw memory shims for `std.fs`, `std.env`, and `std.collections`.

#include "slang/runtime/rt_bigint.h"
#include "coro/worker.hpp"
#include "slang/runtime/rt_os.h"
#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_profile.h"
#include "slang/runtime/rt_string.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <vector>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <cpuid.h>
#elif defined(__aarch64__) && defined(__linux__)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#endif

namespace {

/// @brief Copies a length-delimited string so that it can be passed as a C string.
/// @param p String bytes, not NUL-terminated.
/// @param len Byte length of @p p.
/// @return Owned copy, empty when there is nothing to copy.
std::string to_cstr(const char* p, int64_t len)
{
    if (p == nullptr || len <= 0)
        return {};
    return std::string(p, static_cast<size_t>(len));
}

/// @brief Reports whether @p path holds a NUL byte, which would silently cut it
///        short and make the system call act on a different file.
/// @param path Path to check.
/// @return True when the path must be rejected with `EINVAL`.
bool has_nul(const std::string& path) noexcept
{
    return path.find('\0') != std::string::npos;
}

/// @brief Repeats a system call for as long as a signal interrupts it.
/// @param call Callable returning a negative value and setting `errno` on failure.
/// @return Non-negative result of @p call, or `-errno`.
template <typename Call> int64_t retry_eintr(Call call) noexcept
{
    for (;;) {
        const auto rc = call();
        if (rc >= 0)
            return static_cast<int64_t>(rc);
        if (errno != EINTR)
            return -errno;
    }
}

/// @brief Unpacks a `stat` result into the ABI's optional outputs.
/// @param st Filled `stat` structure.
/// @param out_size Optional output for the size in bytes.
/// @param out_mode Optional output for the permission bits.
/// @param out_kind Optional output: `1` directory, `2` regular file, `0` other.
/// @param out_mtime_ns Optional output for the modification time.
void fill_stat(const struct stat& st, int64_t* out_size, uint32_t* out_mode,
               int32_t* out_kind, int64_t* out_mtime_ns) noexcept
{
    if (out_size != nullptr)
        *out_size = static_cast<int64_t>(st.st_size);
    if (out_mode != nullptr)
        *out_mode = static_cast<uint32_t>(st.st_mode & 07777U);
    if (out_kind != nullptr)
        *out_kind = S_ISDIR(st.st_mode) ? 1 : (S_ISREG(st.st_mode) ? 2 : 0);
    if (out_mtime_ns != nullptr)
        *out_mtime_ns = static_cast<int64_t>(st.st_mtim.tv_sec) * 1'000'000'000 +
                        static_cast<int64_t>(st.st_mtim.tv_nsec);
}

/// @brief Converts a POSIX return code to the ABI convention.
/// @param rc Return code of the call that just ran.
/// @return @p rc, or `-errno` when it is negative.
int32_t ret_errno(ssize_t rc) noexcept
{
    if (rc < 0)
        return -errno;
    return static_cast<int32_t>(rc);
}

/// @brief Turns a size that a program computed into one for `malloc`.
/// @param size Bytes; negative when the program asked for more than there can be.
/// @return At least 1. The program stops when @p size is negative.
size_t byte_count(int64_t size)
{
    if (size < 0)
        slang_rt_panic("RT0003", "out of memory: the size is too large");
    return size > 0 ? static_cast<size_t>(size) : 1U;
}

/// @brief Stores process-wide CLI arguments for `std.env.args()`.
struct ProcessArgsStore {
    std::mutex mu;
    std::vector<std::string> args;
};

/// @brief Returns the process-wide ProcessArgsStore singleton.
/// @return Reference to ProcessArgsStore.
ProcessArgsStore& process_args_store()
{
    static ProcessArgsStore store;
    return store;
}

/// @brief Bit positions for cached runtime CPU feature detection.
enum CpuFeatureBit : uint32_t {
    kCpuSse = 0,
    kCpuSse2,
    kCpuSse3,
    kCpuSsse3,
    kCpuSse41,
    kCpuSse42,
    kCpuPopcnt,
    kCpuAes,
    kCpuPclmul,
    kCpuAvx,
    kCpuAvx2,
    kCpuFma,
    kCpuBmi1,
    kCpuBmi2,
    kCpuLzcnt,
    kCpuSha,
    kCpuAvx512f,
    kCpuAvx512bw,
    kCpuAvx512vl,
    kCpuVaes,
    kCpuVpclmulqdq,
    kCpuNeon,
    kCpuPmull,
    kCpuSha2,
    kCpuSha3,
    kCpuCrc,
    kCpuDotprod,
    kCpuSve,
    kCpuSve2,
};

/// @brief Probes hardware CPU feature flags once and caches them as a bitmask.
/// @return Bitmask indexed by CpuFeatureBit.
uint64_t detect_cpu_features_once() noexcept
{
    uint64_t mask = 0;
    const auto set = [&](CpuFeatureBit bit) { mask |= (uint64_t{1} << bit); };
#if defined(__x86_64__) || defined(_M_X64)
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    const unsigned int max_leaf = __get_cpuid_max(0, nullptr);
    bool os_avx = false;
    bool os_avx512 = false;
    if (max_leaf >= 1 && __get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0) {
        if ((edx & (1U << 25)) != 0) set(kCpuSse);
        if ((edx & (1U << 26)) != 0) set(kCpuSse2);
        if ((ecx & (1U << 0)) != 0) set(kCpuSse3);
        if ((ecx & (1U << 1)) != 0) set(kCpuPclmul);
        if ((ecx & (1U << 9)) != 0) set(kCpuSsse3);
        if ((ecx & (1U << 19)) != 0) set(kCpuSse41);
        if ((ecx & (1U << 20)) != 0) set(kCpuSse42);
        if ((ecx & (1U << 23)) != 0) set(kCpuPopcnt);
        if ((ecx & (1U << 25)) != 0) set(kCpuAes);
        const bool osxsave = (ecx & (1U << 27)) != 0;
        const bool avx_hw = (ecx & (1U << 28)) != 0;
        if (osxsave && avx_hw) {
            uint32_t xcr0_lo = 0, xcr0_hi = 0;
            __asm__ volatile("xgetbv" : "=a"(xcr0_lo), "=d"(xcr0_hi) : "c"(0));
            os_avx = (xcr0_lo & 0x6U) == 0x6U;
            os_avx512 = os_avx && ((xcr0_lo & 0xE0U) == 0xE0U);
        }
        if (os_avx) {
            set(kCpuAvx);
            if ((ecx & (1U << 12)) != 0) set(kCpuFma);
        }
    }
    if (max_leaf >= 7) {
        __cpuid_count(7, 0, eax, ebx, ecx, edx);
        if ((ebx & (1U << 3)) != 0) set(kCpuBmi1);
        if (os_avx && (ebx & (1U << 5)) != 0) set(kCpuAvx2);
        if ((ebx & (1U << 8)) != 0) set(kCpuBmi2);
        if ((ebx & (1U << 29)) != 0) set(kCpuSha);
        if (os_avx512) {
            if ((ebx & (1U << 16)) != 0) set(kCpuAvx512f);
            if ((ebx & (1U << 30)) != 0) set(kCpuAvx512bw);
            if ((ebx & (1U << 31)) != 0) set(kCpuAvx512vl);
        }
        if (os_avx && (ecx & (1U << 9)) != 0) set(kCpuVaes);
        if (os_avx && (ecx & (1U << 10)) != 0) set(kCpuVpclmulqdq);
    }
    const unsigned int max_ext = __get_cpuid_max(0x80000000U, nullptr);
    if (max_ext >= 0x80000001U &&
        __get_cpuid(0x80000001U, &eax, &ebx, &ecx, &edx) != 0) {
        if ((ecx & (1U << 5)) != 0) set(kCpuLzcnt);
    }
#elif defined(__aarch64__) && defined(__linux__)
    const unsigned long hwcap = ::getauxval(AT_HWCAP);
    set(kCpuNeon);
#ifdef HWCAP_AES
    if ((hwcap & HWCAP_AES) != 0) set(kCpuAes);
#endif
#ifdef HWCAP_PMULL
    if ((hwcap & HWCAP_PMULL) != 0) set(kCpuPmull);
#endif
#ifdef HWCAP_SHA2
    if ((hwcap & HWCAP_SHA2) != 0) set(kCpuSha2);
#endif
#ifdef HWCAP_SHA3
    if ((hwcap & HWCAP_SHA3) != 0) set(kCpuSha3);
#endif
#ifdef HWCAP_CRC32
    if ((hwcap & HWCAP_CRC32) != 0) set(kCpuCrc);
#endif
#ifdef HWCAP_ASIMDDP
    if ((hwcap & HWCAP_ASIMDDP) != 0) set(kCpuDotprod);
#endif
#ifdef HWCAP_SVE
    if ((hwcap & HWCAP_SVE) != 0) set(kCpuSve);
#endif
#if defined(AT_HWCAP2) && defined(HWCAP2_SVE2)
    const unsigned long hwcap2 = ::getauxval(AT_HWCAP2);
    if ((hwcap2 & HWCAP2_SVE2) != 0) set(kCpuSve2);
#endif
#endif
    return mask;
}

} // namespace

/// @cond
extern "C" {

int32_t slang_rt_os_open(const char* path, int64_t path_len, int32_t flags,
                         uint32_t mode)
{
    const std::string p = to_cstr(path, path_len);
    if (has_nul(p))
        return -EINVAL;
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

    const slang::rt::BlockingScope makes_up_for_this_worker;
    return static_cast<int32_t>(retry_eintr(
        [&] { return ::open(p.c_str(), oflags, static_cast<mode_t>(mode)); }));
}

int32_t slang_rt_os_close(int32_t fd)
{
    return ::close(fd) < 0 ? -errno : 0;
}

int32_t slang_rt_os_error_kind(int32_t error)
{
    switch (error) {
    case ENOENT:
        return 1;
    case EACCES:
    case EPERM:
        return 2;
    case EEXIST:
        return 3;
    case EAGAIN:
#if EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK:
#endif
        return 4;
    case EPIPE:
        return 5;
    case EINVAL:
        return 6;
    default:
        return 0;
    }
}

int64_t slang_rt_os_read(int32_t fd, uint8_t* buf, int64_t len)
{
    if (len <= 0)
        return 0;
    // A question is seen before the answer is awaited.
    if (fd == STDIN_FILENO)
        (void)slang_rt_stdout_flush();
    const slang::rt::BlockingScope makes_up_for_this_worker;
    return retry_eintr(
        [&] { return ::read(fd, buf, static_cast<size_t>(len)); });
}

int64_t slang_rt_os_write(int32_t fd, const uint8_t* buf, int64_t len)
{
    if (len <= 0)
        return 0;
    // What was printed before comes first.
    if (fd == STDOUT_FILENO || fd == STDERR_FILENO) {
        if (const int32_t error = slang_rt_stdout_flush(); error != 0)
            return error;
    }
    const slang::rt::BlockingScope makes_up_for_this_worker;
    return retry_eintr(
        [&] { return ::write(fd, buf, static_cast<size_t>(len)); });
}

int64_t slang_rt_os_pread(int32_t fd, uint8_t* buf, int64_t len, int64_t offset)
{
    if (len <= 0)
        return 0;
    const slang::rt::BlockingScope makes_up_for_this_worker;
    return retry_eintr([&] {
        return ::pread(fd, buf, static_cast<size_t>(len),
                       static_cast<off_t>(offset));
    });
}

int64_t slang_rt_os_pwrite(int32_t fd, const uint8_t* buf, int64_t len,
                           int64_t offset)
{
    if (len <= 0)
        return 0;
    const slang::rt::BlockingScope makes_up_for_this_worker;
    return retry_eintr([&] {
        return ::pwrite(fd, buf, static_cast<size_t>(len),
                        static_cast<off_t>(offset));
    });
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

int32_t slang_rt_os_fsync(int32_t fd)
{
    return static_cast<int32_t>(retry_eintr([&] { return ::fsync(fd); }));
}

int32_t slang_rt_os_rename(const char* old_p, int64_t old_len,
                           const char* new_p, int64_t new_len)
{
    const std::string op = to_cstr(old_p, old_len);
    const std::string np = to_cstr(new_p, new_len);
    if (has_nul(op) || has_nul(np))
        return -EINVAL;
    return ret_errno(::rename(op.c_str(), np.c_str()));
}

int32_t slang_rt_os_unlink(const char* path, int64_t path_len)
{
    const std::string p = to_cstr(path, path_len);
    if (has_nul(p))
        return -EINVAL;
    return ret_errno(::unlink(p.c_str()));
}

int32_t slang_rt_os_mkdir(const char* path, int64_t path_len, uint32_t mode)
{
    const std::string p = to_cstr(path, path_len);
    if (has_nul(p))
        return -EINVAL;
    return ret_errno(::mkdir(p.c_str(), static_cast<mode_t>(mode)));
}

int32_t slang_rt_os_rmdir(const char* path, int64_t path_len)
{
    const std::string p = to_cstr(path, path_len);
    if (has_nul(p))
        return -EINVAL;
    return ret_errno(::rmdir(p.c_str()));
}

int32_t slang_rt_os_chmod(const char* path, int64_t path_len, uint32_t mode)
{
    const std::string p = to_cstr(path, path_len);
    if (has_nul(p))
        return -EINVAL;
    return ret_errno(::chmod(p.c_str(), static_cast<mode_t>(mode)));
}

int32_t slang_rt_os_fchmod(int32_t fd, uint32_t mode)
{
    return ret_errno(::fchmod(fd, static_cast<mode_t>(mode)));
}

int32_t slang_rt_os_stat(const char* path, int64_t path_len, int64_t* out_size,
                         uint32_t* out_mode, int32_t* out_kind,
                         int64_t* out_mtime_ns)
{
    const std::string p = to_cstr(path, path_len);
    if (has_nul(p))
        return -EINVAL;
    struct stat st {};
    if (::stat(p.c_str(), &st) < 0)
        return -errno;
    fill_stat(st, out_size, out_mode, out_kind, out_mtime_ns);
    return 0;
}

int32_t slang_rt_os_fstat(int32_t fd, int64_t* out_size, uint32_t* out_mode,
                          int32_t* out_kind, int64_t* out_mtime_ns)
{
    struct stat st {};
    if (::fstat(fd, &st) < 0)
        return -errno;
    fill_stat(st, out_size, out_mode, out_kind, out_mtime_ns);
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

int32_t slang_rt_os_map(int32_t fd, int64_t len, void** out)
{
    if (len <= 0)
        return -EINVAL;
    void* at = ::mmap(nullptr, static_cast<size_t>(len), PROT_READ, MAP_PRIVATE, fd, 0);
    if (at == MAP_FAILED)
        return -errno;
    *out = at;
    return 0;
}

int32_t slang_rt_os_unmap(void* at, int64_t len)
{
    return ::munmap(at, static_cast<size_t>(len)) == 0 ? 0 : -errno;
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

int64_t slang_rt_os_wall_ns(void)
{
    struct timespec ts {};
    ::clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL +
           static_cast<int64_t>(ts.tv_nsec);
}

void slang_rt_os_cpu_time(int64_t* out_user, int64_t* out_system)
{
    struct rusage usage {};
    ::getrusage(RUSAGE_SELF, &usage);
    const auto ns = [](const struct timeval& tv) {
        return static_cast<int64_t>(tv.tv_sec) * 1000000000LL +
               static_cast<int64_t>(tv.tv_usec) * 1000LL;
    };
    *out_user = ns(usage.ru_utime);
    *out_system = ns(usage.ru_stime);
}

void* slang_rt_mem_alloc(int64_t size)
{
    const size_t sz = byte_count(size);
    slang_rt_profile_record_alloc(sz);
    void* out = std::calloc(1U, sz);
    if (out == nullptr)
        slang_rt_panic("RT0003", "out of memory");
    return out;
}

void* slang_rt_mem_realloc(void* ptr, int64_t new_size)
{
    const size_t sz = byte_count(new_size);
    slang_rt_profile_record_alloc(sz);
    void* out = std::realloc(ptr, sz);
    if (out == nullptr)
        slang_rt_panic("RT0003", "out of memory");
    return out;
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

int64_t slang_rt_utf8_prefix(const uint8_t* ptr, int64_t len)
{
    const auto tail = [&](int64_t at) {
        return at < len && (ptr[at] & 0xC0U) == 0x80U;
    };
    for (int64_t i = 0; i < len;) {
        const uint8_t b = ptr[i];
        if (b < 0x80U) {
            i += 1;
        } else if (b >= 0xC2U && b <= 0xDFU) {
            if (!tail(i + 1))
                return i;
            i += 2;
        } else if ((b & 0xF0U) == 0xE0U) {
            // Overlong forms and surrogates are not UTF-8.
            if (!tail(i + 1) || !tail(i + 2) ||
                (b == 0xE0U && ptr[i + 1] < 0xA0U) ||
                (b == 0xEDU && ptr[i + 1] > 0x9FU))
                return i;
            i += 3;
        } else if (b >= 0xF0U && b <= 0xF4U) {
            // Overlong forms and values past U+10FFFF are not UTF-8.
            if (!tail(i + 1) || !tail(i + 2) || !tail(i + 3) ||
                (b == 0xF0U && ptr[i + 1] < 0x90U) ||
                (b == 0xF4U && ptr[i + 1] > 0x8FU))
                return i;
            i += 4;
        } else {
            return i;
        }
    }
    return len;
}

void slang_rt_text_cut(const uint8_t* ptr, int64_t len, int64_t at,
                       const char* place)
{
    const auto is_inside = [&](int64_t i) {
        return i < len && (ptr[i] & 0xC0U) == 0x80U;
    };
    int64_t before = at;
    while (before > 0 && is_inside(before))
        --before;
    int64_t after = at;
    while (is_inside(after))
        ++after;
    const std::string message =
        "byte " + std::to_string(at) + " is inside a character, which goes from " +
        std::to_string(before) + " to " + std::to_string(after) + place;
    slang_rt_panic("RT0020", message.c_str());
}

uint64_t slang_rt_hash_seed(void)
{
    static const uint64_t seed = [] {
        uint64_t value = 0;
        slang_rt_os_getrandom(reinterpret_cast<uint8_t*>(&value), sizeof value);
        return value;
    }();
    return seed;
}

uint64_t slang_rt_hash_bytes(uint64_t start, const char* ptr, int64_t len)
{
    uint64_t h = start;
    for (int64_t i = 0; i < len; ++i)
        h = (h ^ static_cast<unsigned char>(ptr[i])) * 1099511628211ULL;
    return h;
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

void slang_rt_set_args(int32_t argc, const char* const* argv)
{
    auto& store = process_args_store();
    std::lock_guard lock(store.mu);
    store.args.clear();
    if (argv == nullptr || argc <= 0)
        return;
    store.args.reserve(static_cast<std::size_t>(argc));
    for (int32_t i = 0; i < argc; ++i)
        store.args.emplace_back(argv[i] != nullptr ? argv[i] : "");
}

int64_t slang_rt_args_count(void)
{
    auto& store = process_args_store();
    std::lock_guard lock(store.mu);
    return static_cast<int64_t>(store.args.size());
}

SlangStr slang_rt_arg_at(int64_t index)
{
    auto& store = process_args_store();
    std::lock_guard lock(store.mu);
    if (index < 0 || static_cast<std::size_t>(index) >= store.args.size())
        return SlangStr{.ptr = "", .len = 0};
    const auto& s = store.args[static_cast<std::size_t>(index)];
    return SlangStr{.ptr = s.c_str(), .len = static_cast<int64_t>(s.size())};
}

int32_t slang_rt_cpu_has(const char* name, int64_t len)
{
    if (name == nullptr || len <= 0)
        return 0;
    static const uint64_t mask = detect_cpu_features_once();
    const std::string_view feat(name, static_cast<std::size_t>(len));
    const auto has = [&](CpuFeatureBit bit) -> int32_t {
        return (mask & (uint64_t{1} << bit)) != 0 ? 1 : 0;
    };
    if (feat == "sse") return has(kCpuSse);
    if (feat == "sse2") return has(kCpuSse2);
    if (feat == "sse3") return has(kCpuSse3);
    if (feat == "ssse3") return has(kCpuSsse3);
    if (feat == "sse4.1") return has(kCpuSse41);
    if (feat == "sse4.2") return has(kCpuSse42);
    if (feat == "popcnt") return has(kCpuPopcnt);
    if (feat == "aes") return has(kCpuAes);
    if (feat == "pclmul") return has(kCpuPclmul);
    if (feat == "avx") return has(kCpuAvx);
    if (feat == "avx2") return has(kCpuAvx2);
    if (feat == "fma") return has(kCpuFma);
    if (feat == "bmi1") return has(kCpuBmi1);
    if (feat == "bmi2") return has(kCpuBmi2);
    if (feat == "lzcnt") return has(kCpuLzcnt);
    if (feat == "sha") return has(kCpuSha);
    if (feat == "avx512f") return has(kCpuAvx512f);
    if (feat == "avx512bw") return has(kCpuAvx512bw);
    if (feat == "avx512vl") return has(kCpuAvx512vl);
    if (feat == "vaes") return has(kCpuVaes);
    if (feat == "vpclmulqdq") return has(kCpuVpclmulqdq);
    if (feat == "neon") return has(kCpuNeon);
    if (feat == "pmull") return has(kCpuPmull);
    if (feat == "sha2") return has(kCpuSha2);
    if (feat == "sha3") return has(kCpuSha3);
    if (feat == "crc") return has(kCpuCrc);
    if (feat == "dotprod") return has(kCpuDotprod);
    if (feat == "sve") return has(kCpuSve);
    if (feat == "sve2") return has(kCpuSve2);
    return 0;
}

} // extern "C"
/// @endcond

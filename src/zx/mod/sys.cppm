// The errors sets here should correspond 1-to-1 with the linux manpages
// section (2). Section (3) is for library functions, section (2) is for the
// direct syscalls.

export module zx:sys;
import :syscall;
import :def;
import :perf_event;
import :statx;
import :io_uring;
import :signal;
import :backtrace;

export namespace zx {

namespace sys {

// echo '#include <sys/mman.h>' | gcc -E - -dM | grep "#define MAP_"
constexpr i32 MAP_SHARED = 0x01;
constexpr i32 MAP_PRIVATE = 0x02;
constexpr i32 MAP_ANONYMOUS = 0x20;
constexpr i32 MAP_LOCKED = 0x02000;
constexpr i32 MAP_POPULATE = 0x08000;
constexpr i32 MAP_HUGETLB = 0x40000;

constexpr i32 MAP_HUGE_SHIFT = 26;
constexpr i32 MAP_HUGE_2MB = (21 << MAP_HUGE_SHIFT);
constexpr i32 MAP_HUGE_1GB = (30 << MAP_HUGE_SHIFT);

constexpr i32 PROT_NONE = 0x0;
constexpr i32 PROT_READ = 0x1;
constexpr i32 PROT_WRITE = 0x2;
constexpr i32 PROT_EXEC = 0x4;

// echo '#include <sys/fcntl.h>' | gcc -E -dM -xc - | grep -i "O_"
constexpr i32 O_RDONLY = 00;
constexpr i32 O_WRONLY = 01;
constexpr i32 O_RDWR = 02;
constexpr i32 O_NOCTTY = 0400;
constexpr i32 O_ACCMODE = 0003;
constexpr i32 O_NONBLOCK = 04000;
constexpr i32 O_NDELAY = O_NONBLOCK;
constexpr i32 O_ASYNC = 020000;
constexpr i32 O_SYNC = 04010000;
constexpr i32 O_RSYNC = O_SYNC;
constexpr i32 O_FSYNC = O_SYNC;
constexpr i32 O_DSYNC = 010000;
constexpr i32 O_APPEND = 02000;
constexpr i32 O_DIRECTORY = 0200000;
constexpr i32 O_EXCL = 0200;
constexpr i32 O_CLOEXEC = 02000000;
constexpr i32 O_CREAT = 0100;
constexpr i32 O_TRUNC = 01000;
constexpr i32 O_DIRECT = 040000;
constexpr i32 O_NOFOLLOW = 0400000;
constexpr i32 O_PATH = 010000000;
constexpr i32 O_TMPFILE = (020000000 | O_DIRECTORY);

// grep -n -A18 'struct open_how' /usr/include/linux/openat2.h
extern "C" struct OpenHow {
    u64 flags;
    u64 mode;
    u64 resolve;
};
static_assert(sizeof(OpenHow) == 24);
static_assert(alignof(OpenHow) == 8);
static_assert(__builtin_offsetof(OpenHow, flags) == 0);
static_assert(__builtin_offsetof(OpenHow, mode) == 8);
static_assert(__builtin_offsetof(OpenHow, resolve) == 16);

// grep -n -E 'OPENAT2_REGULAR|RESOLVE_' /usr/include/linux/openat2.h
// OPENAT2_REGULAR is in the upper 32 bits so open(2)/openat(2) cannot spell it.
constexpr u64 OPENAT2_REGULAR = u64{1} << 32;
constexpr u64 RESOLVE_NO_XDEV = 0x01;
constexpr u64 RESOLVE_NO_MAGICLINKS = 0x02;
constexpr u64 RESOLVE_NO_SYMLINKS = 0x04;
constexpr u64 RESOLVE_BENEATH = 0x08;
constexpr u64 RESOLVE_IN_ROOT = 0x10;
constexpr u64 RESOLVE_CACHED = 0x20;

// echo '#include <sys/fcntl.h>' | gcc -E -dM -xc - | grep -i "S_"
constexpr u32 S_IFBLK = 0060000;
constexpr u32 S_IFIFO = 0010000;
constexpr u32 S_IREAD = 0400;
constexpr u32 S_ISVTX = 01000;
constexpr u32 S_IFCHR = 0020000;
constexpr u32 S_IFREG = 0100000;
constexpr u32 S_IFDIR = 0040000;
constexpr u32 S_IWRITE = 0200;
constexpr u32 S_IEXEC = 0100;
constexpr u32 S_IFLNK = 0120000;
constexpr u32 S_IFSOCK = 0140000;
constexpr u32 S_ISUID = 04000;
constexpr u32 S_IFMT = 0170000;
constexpr u32 S_ISGID = 02000;
constexpr u32 S_IWUSR = S_IWRITE;
constexpr u32 S_IXUSR = S_IEXEC;
constexpr u32 S_IXGRP = (S_IXUSR >> 3);
constexpr u32 S_IXOTH = (S_IXGRP >> 3);
constexpr u32 S_IRWXU = (S_IREAD | S_IWRITE | S_IEXEC);
constexpr u32 S_IWGRP = (S_IWUSR >> 3);
constexpr u32 S_IRWXG = (S_IRWXU >> 3);
constexpr u32 S_IRWXO = (S_IRWXG >> 3);
constexpr u32 S_IRUSR = S_IREAD;
constexpr u32 S_IWOTH = (S_IWGRP >> 3);
constexpr u32 S_IRGRP = (S_IRUSR >> 3);
constexpr u32 S_IROTH = (S_IRGRP >> 3);

// echo '#define _GNU_SOURCE 1
// #include <sys/fcntl.h>' | gcc -E -dM -xc - | grep -i "AT_"
constexpr i32 AT_EMPTY_PATH = 0x1000;
constexpr i32 AT_REMOVEDIR = 0x200;
constexpr i32 AT_NO_AUTOMOUNT = 0x800;
constexpr i32 AT_SYMLINK_NOFOLLOW = 0x100;
constexpr i32 AT_SYMLINK_FOLLOW = 0x400;
constexpr i32 AT_STATX_SYNC_AS_STAT = 0x0000;
constexpr i32 AT_STATX_FORCE_SYNC = 0x2000;
constexpr i32 AT_STATX_DONT_SYNC = 0x4000;
constexpr i32 AT_FDCWD = -100;

// grep -n "RENAME_" /usr/include/linux/fs.h
constexpr u32 RENAME_NOREPLACE = 1;
constexpr u32 RENAME_EXCHANGE = 2;
constexpr u32 RENAME_WHITEOUT = 4;

constexpr i32 STDIN = 0;
constexpr i32 STDOUT = 1;
constexpr i32 STDERR = 2;

// grep -n "EXIT_" /usr/include/stdlib.h
constexpr i32 EXIT_FAILURE = 1;
constexpr i32 EXIT_SUCCESS = 0;

// echo '#include <sys/types.h>' | gcc -E -dM | grep -E "SEEK_"
constexpr i32 SEEK_SET = 0;
constexpr i32 SEEK_CUR = 1;
constexpr i32 SEEK_END = 2;

// echo '#define _GNU_SOURCE 1
// #include <sys/resource.h>' | gcc -E -dM -xc - | grep -E "RUSAGE_"
constexpr i32 RUSAGE_SELF = 0;
constexpr i32 RUSAGE_CHILDREN = -1;
constexpr i32 RUSAGE_THREAD = 1;

// grep -n -A2 'ITIMER_REAL' /usr/include/linux/time.h
constexpr i32 ITIMER_REAL = 0;
constexpr i32 ITIMER_VIRTUAL = 1;
constexpr i32 ITIMER_PROF = 2;

// echo '#include <errno.h>' | gcc -E -dM -xc - | grep -E "^#define E"
constexpr u64 EAGAIN = 11;
constexpr u64 EMULTIHOP = 72;
constexpr u64 EUNATCH = 49;
constexpr u64 EAFNOSUPPORT = 97;
constexpr u64 ELIBMAX = 82;
constexpr u64 EREMCHG = 78;
constexpr u64 EACCES = 13;
constexpr u64 EDESTADDRREQ = 89;
constexpr u64 EILSEQ = 84;
constexpr u64 ESPIPE = 29;
constexpr u64 EMLINK = 31;
constexpr u64 EOWNERDEAD = 130;
constexpr u64 ENOTTY = 25;
constexpr u64 EBADE = 52;
constexpr u64 EBADF = 9;
constexpr u64 EBADR = 53;
constexpr u64 EADV = 68;
constexpr u64 ERANGE = 34;
constexpr u64 ECANCELED = 125;
constexpr u64 ETXTBSY = 26;
constexpr u64 ENOMEM = 12;
constexpr u64 EINPROGRESS = 115;
constexpr u64 ENOTBLK = 15;
constexpr u64 EPROTOTYPE = 91;
constexpr u64 ERESTART = 85;
constexpr u64 EISNAM = 120;
constexpr u64 ENOMSG = 42;
constexpr u64 EALREADY = 114;
constexpr u64 ETIMEDOUT = 110;
constexpr u64 ENODATA = 61;
constexpr u64 EINTR = 4;
constexpr u64 ENOLINK = 67;
constexpr u64 ECHILD = 10;
constexpr u64 EPERM = 1;
constexpr u64 ELOOP = 40;
constexpr u64 ESTALE = 116;
constexpr u64 ENOTSOCK = 88;
constexpr u64 EKEYREJECTED = 129;
constexpr u64 ENOSR = 63;
constexpr u64 EBADMSG = 74;
constexpr u64 ELNRNG = 48;
constexpr u64 ENOTUNIQ = 76;
constexpr u64 ENOSYS = 38;
constexpr u64 EDEADLK = 35;
constexpr u64 EPIPE = 32;
constexpr u64 EBFONT = 59;
constexpr u64 ERFKILL = 132;
constexpr u64 EREMOTE = 66;
constexpr u64 ETOOMANYREFS = 109;
constexpr u64 EPFNOSUPPORT = 96;
constexpr u64 EOPNOTSUPP = 95;
constexpr u64 ENOTSUP = EOPNOTSUPP;
constexpr u64 ESRMNT = 69;
constexpr u64 ENONET = 64;
constexpr u64 ENOTNAM = 118;
constexpr u64 ELIBEXEC = 83;
constexpr u64 ENOCSI = 50;
constexpr u64 ENOTEMPTY = 39;
constexpr u64 EADDRINUSE = 98;
constexpr u64 ENETRESET = 102;
constexpr u64 EISDIR = 21;
constexpr u64 EIDRM = 43;
constexpr u64 ECOMM = 70;
constexpr u64 ECONNABORTED = 103;
constexpr u64 EHOSTUNREACH = 113;
constexpr u64 EBADFD = 77;
constexpr u64 EL3HLT = 46;
constexpr u64 EL2HLT = 51;
constexpr u64 ENOKEY = 126;
constexpr u64 EINVAL = 22;
constexpr u64 EADDRNOTAVAIL = 99;
constexpr u64 ESHUTDOWN = 108;
constexpr u64 EFSBADCRC = EBADMSG;
constexpr u64 ELIBSCN = 81;
constexpr u64 ENAVAIL = 119;
constexpr u64 ENOSTR = 60;
constexpr u64 EMFILE = 24;
constexpr u64 EOVERFLOW = 75;
constexpr u64 EUCLEAN = 117;
constexpr u64 ENOMEDIUM = 123;
constexpr u64 EBUSY = 16;
constexpr u64 EPROTO = 71;
constexpr u64 ENODEV = 19;
constexpr u64 EKEYEXPIRED = 127;
constexpr u64 EROFS = 30;
constexpr u64 ELIBACC = 79;
constexpr u64 EHWPOISON = 133;
constexpr u64 EFTYPE = 134;
constexpr u64 E2BIG = 7;
constexpr u64 ECONNRESET = 104;
constexpr u64 ENXIO = 6;
constexpr u64 EBADRQC = 56;
constexpr u64 EL3RST = 47;
constexpr u64 ENAMETOOLONG = 36;
constexpr u64 ESOCKTNOSUPPORT = 94;
constexpr u64 EDOTDOT = 73;
constexpr u64 ETIME = 62;
constexpr u64 EPROTONOSUPPORT = 93;
constexpr u64 ENOTRECOVERABLE = 131;
constexpr u64 EIO = 5;
constexpr u64 ENETUNREACH = 101;
constexpr u64 EXDEV = 18;
constexpr u64 EDQUOT = 122;
constexpr u64 EREMOTEIO = 121;
constexpr u64 ENOSPC = 28;
constexpr u64 ENOEXEC = 8;
constexpr u64 EMSGSIZE = 90;
constexpr u64 EBADSLT = 57;
constexpr u64 EDOM = 33;
constexpr u64 EFBIG = 27;
constexpr u64 ESRCH = 3;
constexpr u64 ECHRNG = 44;
constexpr u64 EHOSTDOWN = 112;
constexpr u64 ENOLCK = 37;
constexpr u64 ENFILE = 23;
constexpr u64 ENOTCONN = 107;
constexpr u64 EDEADLOCK = EDEADLK;
constexpr u64 EFSCORRUPTED = EUCLEAN;
constexpr u64 ENOANO = 55;
constexpr u64 EISCONN = 106;
constexpr u64 EUSERS = 87;
constexpr u64 ENETDOWN = 100;
constexpr u64 ENOPROTOOPT = 92;
constexpr u64 ENOBUFS = 105;
constexpr u64 EFAULT = 14;
constexpr u64 EWOULDBLOCK = EAGAIN;
constexpr u64 ELIBBAD = 80;
constexpr u64 ESTRPIPE = 86;
constexpr u64 ECONNREFUSED = 111;
constexpr u64 EEXIST = 17;
constexpr u64 EL2NSYNC = 45;
constexpr u64 ENOENT = 2;
constexpr u64 ENOPKG = 65;
constexpr u64 EXFULL = 54;
constexpr u64 EKEYREVOKED = 128;
constexpr u64 ENOTDIR = 20;
constexpr u64 EMEDIUMTYPE = 124;

// echo '#include <sys/syscall.h>' | gcc -E -dM -xc - | grep -i "read"
constexpr u64 NR_READ = 0;
constexpr u64 NR_WRITE = 1;
constexpr u64 NR_OPEN = 2;
constexpr u64 NR_CLOSE = 3;
constexpr u64 NR_MMAP = 9;
constexpr u64 NR_MPROTECT = 10;
constexpr u64 NR_MUNMAP = 11;
constexpr u64 NR_MADVISE = 28;
constexpr u64 NR_SETITIMER = 38;
constexpr u64 NR_EXIT_GROUP = 231;
constexpr u64 NR_EXIT = 60;
constexpr u64 NR_MKDIRAT = 258;
constexpr u64 NR_UNLINKAT = 263;
constexpr u64 NR_LINKAT = 265;
constexpr u64 NR_RENAMEAT2 = 316;
constexpr u64 NR_PREAD64 = 17;
constexpr u64 NR_PWRITE64 = 18;
constexpr u64 NR_LSEEK = 8;
constexpr u64 NR_GETRANDOM = 318;
constexpr u64 NR_FTRUNCATE = 77;
constexpr u64 NR_RT_SIGRETURN = 15;
constexpr u64 NR_RT_SIGACTION = 13;
constexpr u64 NR_RT_SIGALTSTACK = 131;
constexpr u64 NR_PRCTL = 157;
constexpr u64 NR_GETPPID = 110;
constexpr u64 NR_GETTID = 186;
constexpr u64 NR_SCHED_YIELD = 24;
constexpr u64 NR_GETRUSAGE = 98;
constexpr u64 NR_IOCTL = 16;
constexpr u64 NR_STATX = 332;
constexpr u64 NR_PERF_EVENT_OPEN = 298;
constexpr u64 NR_IO_URING_SETUP = 425;
constexpr u64 NR_IO_URING_ENTER = 426;
constexpr u64 NR_IO_URING_REGISTER = 427;
constexpr u64 NR_OPENAT2 = 437;
constexpr u64 NR_GETDENTS64 = 217;

// echo '#include <sys/random.h>' | gcc -E -dM -xc - | grep -E "GRND"
constexpr u32 GRND_INSECURE = 0x04;
constexpr u32 GRND_NONBLOCK = 0x01;
constexpr u32 GRND_RANDOM = 0x02;

constexpr u64 SUCCESS = 0;

inline u64 errno_(u64 ret) {
    i64 const sgnd = (i64)ret;
    if (sgnd > -4096 && sgnd < 0) {
        return (u64)-sgnd;
    } else {
        return SUCCESS;
    }
}

enum class [[nodiscard]] ReadStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAgain,
    EBadF,
    EFault,
    EIntr,
    EInval,
    EIo,
    EIsDir,
};

inline ReadStatus read(Backtrace *_Nullable err_bt, i32 fd, u8 *buf, u64 count,
                       u64 *n_read) {
    if (n_read == nullptr || buf == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return ReadStatus::Nullptr;
    }

    u64 const res = syscall3(NR_READ, (u64)fd, (u64)buf, count);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        *n_read = U64_MAX;

        // don't need to handle these separately since they are the same value.
        static_assert(EAGAIN == EWOULDBLOCK);

        switch (errno) {
        case EAGAIN: {
            Backtrace::collect(err_bt);
            return ReadStatus::EAgain;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return ReadStatus::EBadF;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return ReadStatus::EFault;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return ReadStatus::EIntr;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return ReadStatus::EInval;
        }
        case EIO: {
            Backtrace::collect(err_bt);
            return ReadStatus::EIo;
        }
        case EISDIR: {
            Backtrace::collect(err_bt);
            return ReadStatus::EIsDir;
        }
        default: {
            Backtrace::collect(err_bt);
            return ReadStatus::UnexpectedErr;
        }
        }
    }
    *n_read = res;
    return ReadStatus::Ok;
}

enum class [[nodiscard]] WriteStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAgain,
    EBadF,
    EDestAddrReq,
    EDQuot,
    EFault,
    EFBig,
    EIntr,
    EInval,
    EIo,
    ENoSpc,
    EPerm,
    EPipe,
};

inline WriteStatus write(Backtrace *_Nullable err_bt, i32 fd, u8 const *buf,
                         u64 count, u64 *n_written) {
    if (n_written == nullptr || buf == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return WriteStatus::Nullptr;
    }

    u64 const res = syscall3(NR_WRITE, (u64)fd, (u64)buf, count);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        *n_written = U64_MAX;

        switch (errno) {
        case EAGAIN: {
            Backtrace::collect(err_bt);
            return WriteStatus::EAgain;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return WriteStatus::EBadF;
        }
        case EDESTADDRREQ: {
            Backtrace::collect(err_bt);
            return WriteStatus::EDestAddrReq;
        }
        case EDQUOT: {
            Backtrace::collect(err_bt);
            return WriteStatus::EDQuot;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return WriteStatus::EFault;
        }
        case EFBIG: {
            Backtrace::collect(err_bt);
            return WriteStatus::EFBig;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return WriteStatus::EIntr;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return WriteStatus::EInval;
        }
        case EIO: {
            Backtrace::collect(err_bt);
            return WriteStatus::EIo;
        }
        case ENOSPC: {
            Backtrace::collect(err_bt);
            return WriteStatus::ENoSpc;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return WriteStatus::EPerm;
        }
        case EPIPE: {
            Backtrace::collect(err_bt);
            return WriteStatus::EPipe;
        }
        default: {
            Backtrace::collect(err_bt);
            return WriteStatus::UnexpectedErr;
        }
        }
    }

    *n_written = res;
    return WriteStatus::Ok;
}

enum class [[nodiscard]] OpenStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAcces,
    EBadF,
    EBusy,
    EDQuot,
    EExist,
    EFault,
    EFBig,
    EIntr,
    EInval,
    EIsDir,
    ELoop,
    EMFile,
    ENameTooLong,
    ENFile,
    ENoDev,
    ENoEnt,
    ENoMem,
    ENoSpc,
    ENotDir,
    ENXIo,
    EOpNotSupp,
    EOverflow,
    EPerm,
    ERoFs,
    ETxtBsy,
    EWouldBlock,
};

inline OpenStatus open(Backtrace *_Nullable err_bt, u8 const *path, i32 flags,
                       u32 mode, i32 *fd) {
    if (path == nullptr || fd == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return OpenStatus::Nullptr;
    }

    u64 const res = syscall3(NR_OPEN, (u64)path, (u64)flags, mode);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        *fd = -1;

        switch (errno) {
        case EACCES: {
            Backtrace::collect(err_bt);
            return OpenStatus::EAcces;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return OpenStatus::EBadF;
        }
        case EBUSY: {
            Backtrace::collect(err_bt);
            return OpenStatus::EBusy;
        }
        case EDQUOT: {
            Backtrace::collect(err_bt);
            return OpenStatus::EDQuot;
        }
        case EEXIST: {
            Backtrace::collect(err_bt);
            return OpenStatus::EExist;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return OpenStatus::EFault;
        }
        case EFBIG: {
            Backtrace::collect(err_bt);
            return OpenStatus::EFBig;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return OpenStatus::EIntr;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return OpenStatus::EInval;
        }
        case EISDIR: {
            Backtrace::collect(err_bt);
            return OpenStatus::EIsDir;
        }
        case ELOOP: {
            Backtrace::collect(err_bt);
            return OpenStatus::ELoop;
        }
        case EMFILE: {
            Backtrace::collect(err_bt);
            return OpenStatus::EMFile;
        }
        case ENAMETOOLONG: {
            Backtrace::collect(err_bt);
            return OpenStatus::ENameTooLong;
        }
        case ENFILE: {
            Backtrace::collect(err_bt);
            return OpenStatus::ENFile;
        }
        case ENODEV: {
            Backtrace::collect(err_bt);
            return OpenStatus::ENoDev;
        }
        case ENOENT: {
            Backtrace::collect(err_bt);
            return OpenStatus::ENoEnt;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return OpenStatus::ENoMem;
        }
        case ENOSPC: {
            Backtrace::collect(err_bt);
            return OpenStatus::ENoSpc;
        }
        case ENOTDIR: {
            Backtrace::collect(err_bt);
            return OpenStatus::ENotDir;
        }
        case ENXIO: {
            Backtrace::collect(err_bt);
            return OpenStatus::ENXIo;
        }
        case EOPNOTSUPP: {
            Backtrace::collect(err_bt);
            return OpenStatus::EOpNotSupp;
        }
        case EOVERFLOW: {
            Backtrace::collect(err_bt);
            return OpenStatus::EOverflow;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return OpenStatus::EPerm;
        }
        case EROFS: {
            Backtrace::collect(err_bt);
            return OpenStatus::ERoFs;
        }
        case ETXTBSY: {
            Backtrace::collect(err_bt);
            return OpenStatus::ETxtBsy;
        }
        case EWOULDBLOCK: {
            Backtrace::collect(err_bt);
            return OpenStatus::EWouldBlock;
        }
        default: {
            Backtrace::collect(err_bt);
            return OpenStatus::UnexpectedErr;
        }
        }
    }

    *fd = (i32)res;
    return OpenStatus::Ok;
}

enum class [[nodiscard]] OpenAt2Status : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAcces,
    EBadF,
    EBusy,
    EDQuot,
    EExist,
    EFault,
    EFBig,
    EIntr,
    EInval,
    EIsDir,
    ELoop,
    EMFile,
    ENameTooLong,
    ENFile,
    ENoDev,
    ENoEnt,
    ENoMem,
    ENoSpc,
    ENotDir,
    ENXIo,
    EOpNotSupp,
    EOverflow,
    EPerm,
    ERoFs,
    ETxtBsy,
    EWouldBlock,
    E2Big,
    EXDev,
    EFType,
};

inline OpenAt2Status openat2(Backtrace *_Nullable err_bt, i32 dirfd,
                             u8 const *path, OpenHow const *how, u64 size,
                             i32 *fd) {
    if (path == nullptr || how == nullptr || fd == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return OpenAt2Status::Nullptr;
    }

    u64 const res = syscall4(NR_OPENAT2, (u64)dirfd, (u64)path, (u64)how, size);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        *fd = -1;

        static_assert(EAGAIN == EWOULDBLOCK);

        switch (errno) {
        case EACCES: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EAcces;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EBadF;
        }
        case EBUSY: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EBusy;
        }
        case EDQUOT: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EDQuot;
        }
        case EEXIST: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EExist;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EFault;
        }
        case EFBIG: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EFBig;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EIntr;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EInval;
        }
        case EISDIR: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EIsDir;
        }
        case ELOOP: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ELoop;
        }
        case EMFILE: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EMFile;
        }
        case ENAMETOOLONG: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ENameTooLong;
        }
        case ENFILE: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ENFile;
        }
        case ENODEV: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ENoDev;
        }
        case ENOENT: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ENoEnt;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ENoMem;
        }
        case ENOSPC: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ENoSpc;
        }
        case ENOTDIR: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ENotDir;
        }
        case ENXIO: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ENXIo;
        }
        case EOPNOTSUPP: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EOpNotSupp;
        }
        case EOVERFLOW: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EOverflow;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EPerm;
        }
        case EROFS: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ERoFs;
        }
        case ETXTBSY: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::ETxtBsy;
        }
        case EAGAIN: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EWouldBlock;
        }
        case E2BIG: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::E2Big;
        }
        case EXDEV: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EXDev;
        }
        case EFTYPE: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::EFType;
        }
        default: {
            Backtrace::collect(err_bt);
            return OpenAt2Status::UnexpectedErr;
        }
        }
    }

    *fd = (i32)res;
    return OpenAt2Status::Ok;
}

enum class [[nodiscard]] CloseStatus : u8_c {
    Ok = 0,
    UnexpectedErr,
    EBadF,
    EIntr,
    EIo,
    ENoSpc,
    EDQuot,
};

inline CloseStatus close(Backtrace *_Nullable err_bt, i32 fd) {
    u64 const res = syscall1(NR_CLOSE, (u64)fd);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EBADF: {
            Backtrace::collect(err_bt);
            return CloseStatus::EBadF;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return CloseStatus::EIntr;
        }
        case EIO: {
            Backtrace::collect(err_bt);
            return CloseStatus::EIo;
        }
        case ENOSPC: {
            Backtrace::collect(err_bt);
            return CloseStatus::ENoSpc;
        }
        case EDQUOT: {
            Backtrace::collect(err_bt);
            return CloseStatus::EDQuot;
        }
        default: {
            Backtrace::collect(err_bt);
            return CloseStatus::UnexpectedErr;
        }
        }
    }

    return CloseStatus::Ok;
}

enum class [[nodiscard]] MMapStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAcces,
    EAgain,
    EBadF,
    EExist,
    EInval,
    ENFile,
    ENoDev,
    ENoMem,
    EOverflow,
    EPerm,
    ETxtBsy,
};

inline MMapStatus mmap_err_(Backtrace *_Nullable err_bt, u64 errno) {
    switch (errno) {
    case EACCES: {
        Backtrace::collect(err_bt);
        return MMapStatus::EAcces;
    }
    case EAGAIN: {
        Backtrace::collect(err_bt);
        return MMapStatus::EAgain;
    }
    case EBADF: {
        Backtrace::collect(err_bt);
        return MMapStatus::EBadF;
    }
    case EEXIST: {
        Backtrace::collect(err_bt);
        return MMapStatus::EExist;
    }
    case EINVAL: {
        Backtrace::collect(err_bt);
        return MMapStatus::EInval;
    }
    case ENFILE: {
        Backtrace::collect(err_bt);
        return MMapStatus::ENFile;
    }
    case ENODEV: {
        Backtrace::collect(err_bt);
        return MMapStatus::ENoDev;
    }
    case ENOMEM: {
        Backtrace::collect(err_bt);
        return MMapStatus::ENoMem;
    }
    case EOVERFLOW: {
        Backtrace::collect(err_bt);
        return MMapStatus::EOverflow;
    }
    case EPERM: {
        Backtrace::collect(err_bt);
        return MMapStatus::EPerm;
    }
    case ETXTBSY: {
        Backtrace::collect(err_bt);
        return MMapStatus::ETxtBsy;
    }
    default: {
        Backtrace::collect(err_bt);
        return MMapStatus::UnexpectedErr;
    }
    }
}

inline MMapStatus mmap(Backtrace *_Nullable err_bt, u8 *_Nullable addr,
                       u64 length, i32 prot, i32 flags, i32 fd, i64 offset,
                       u8 **mem) {
    if (mem == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return MMapStatus::Nullptr;
    }

    u64 const res = syscall6(NR_MMAP, (u64)addr, length, (u64)prot, (u64)flags,
                             (u64)fd, (u64)offset);
    u64 const errno = errno_(res);

    if (errno != SUCCESS) [[unlikely]] {
        *mem = nullptr;
        return mmap_err_(err_bt, errno);
    }

    *mem = (u8 *)res;
    return MMapStatus::Ok;
}

inline MMapStatus munmap(Backtrace *_Nullable err_bt, u8 *mem, u64 length) {
    if (mem == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return MMapStatus::Nullptr;
    }

    u64 const res = syscall2(NR_MUNMAP, (u64)mem, length);
    u64 const errno = errno_(res);

    if (errno != SUCCESS) [[unlikely]] {
        return mmap_err_(err_bt, errno);
    }

    return MMapStatus::Ok;
}

enum class [[nodiscard]] MProtectStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAcces,
    EInval,
    ENoMem,
};

inline MProtectStatus mprotect(Backtrace *_Nullable err_bt, u8 *addr,
                               u64 length, i32 prot) {
    if (addr == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return MProtectStatus::Nullptr;
    }

    u64 const res = syscall3(NR_MPROTECT, (u64)addr, length, (u64)prot);
    u64 const errno = errno_(res);

    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EACCES: {
            Backtrace::collect(err_bt);
            return MProtectStatus::EAcces;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return MProtectStatus::EInval;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return MProtectStatus::ENoMem;
        }
        default: {
            Backtrace::collect(err_bt);
            return MProtectStatus::UnexpectedErr;
        }
        }
    }

    return MProtectStatus::Ok;
}

[[noreturn]] inline void exit_group(i32 status) {
    syscall1(NR_EXIT_GROUP, (u64)status);
    // should never reach this but we put it to make sure
    // that this function doesn't return and the compiler is happy
    // about the [[noreturn]] annotation.
    __builtin_trap();
}

[[noreturn]] inline void exit(i32 status) {
    syscall1(NR_EXIT, (u64)status);
    // should never reach this but we put it to make sure
    // that this function doesn't return and the compiler is happy
    // about the [[noreturn]] annotation.
    __builtin_trap();
}

enum class [[nodiscard]] PerfEventOpenStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    InvalidFd,
    E2Big,
    EAcces,
    EBadF,
    EBusy,
    EFault,
    EIntr,
    EInval,
    EMFile,
    ENoDev,
    ENoEnt,
    ENoSpc,
    ENoSys,
    EOpNotSupp,
    EOverflow,
    EPerm,
    ESrch,
};

inline PerfEventOpenStatus perf_event_open(Backtrace *_Nullable err_bt,
                                           perf_event::PerfEventAttr *attr,
                                           i32 pid, i32 cpu, i32 group_fd,
                                           u64 flags, i32 *fd) {
    if (attr == nullptr || fd == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return PerfEventOpenStatus::Nullptr;
    }

    u64 const res = syscall5(NR_PERF_EVENT_OPEN, (u64)attr, (u64)pid, (u64)cpu,
                             (u64)group_fd, flags);
    u64 const errno = errno_(res);

    if (errno != SUCCESS) [[unlikely]] {
        *fd = -1;
        switch (errno) {
        case E2BIG: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::E2Big;
        }
        case EACCES: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::EAcces;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::EBadF;
        }
        case EBUSY: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::EBusy;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::EFault;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::EIntr;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::EInval;
        }
        case EMFILE: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::EMFile;
        }
        case ENODEV: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::ENoDev;
        }
        case ENOENT: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::ENoEnt;
        }
        case ENOSPC: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::ENoSpc;
        }
        case ENOSYS: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::ENoSys;
        }
        case EOPNOTSUPP: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::EOpNotSupp;
        }
        case EOVERFLOW: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::EOverflow;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::EPerm;
        }
        case ESRCH: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::ESrch;
        }
        default: {
            Backtrace::collect(err_bt);
            return PerfEventOpenStatus::UnexpectedErr;
        }
        }
    }
    i32 const ret_fd = (i32)res;
    if (ret_fd < 0) [[unlikely]] {
        Backtrace::collect(err_bt);
        *fd = -1;
        return PerfEventOpenStatus::InvalidFd;
    }

    *fd = ret_fd;
    return PerfEventOpenStatus::Ok;
}

enum class [[nodiscard]] StatXStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAcces,
    EBadF,
    EFault,
    EInval,
    ELoop,
    ENameTooLong,
    ENoEnt,
    ENoMem,
    ENotDir,
};

inline StatXStatus statx(Backtrace *_Nullable err_bt, i32 dirfd,
                         u8 const *_Nullable path, i32 flags, u32 mask,
                         statx::StatX *statxbuf) {
    if (statxbuf == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return StatXStatus::Nullptr;
    }
    __builtin_memset(statxbuf, 0, sizeof(statx::StatX));
    u64 const res = syscall5(NR_STATX, (u64)dirfd, (u64)path, (u64)flags,
                             (u64)mask, (u64)statxbuf);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EACCES: {
            Backtrace::collect(err_bt);
            return StatXStatus::EAcces;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return StatXStatus::EBadF;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return StatXStatus::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return StatXStatus::EInval;
        }
        case ELOOP: {
            Backtrace::collect(err_bt);
            return StatXStatus::ELoop;
        }
        case ENAMETOOLONG: {
            Backtrace::collect(err_bt);
            return StatXStatus::ENameTooLong;
        }
        case ENOENT: {
            Backtrace::collect(err_bt);
            return StatXStatus::ENoEnt;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return StatXStatus::ENoMem;
        }
        case ENOTDIR: {
            Backtrace::collect(err_bt);
            return StatXStatus::ENotDir;
        }
        default: {
            Backtrace::collect(err_bt);
            return StatXStatus::UnexpectedErr;
        }
        }
    }

    return StatXStatus::Ok;
}

enum class [[nodiscard]] IoUringSetupStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EFault,
    EInval,
    EMFile,
    ENFile,
    ENoMem,
    EPerm,
    ENXIo,
};

inline IoUringSetupStatus io_uring_setup(Backtrace *_Nullable err_bt,
                                         u32 n_entries,
                                         io_uring::IoUringParams *params,
                                         i32 *fd) {
    if (fd == nullptr || params == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return IoUringSetupStatus::Nullptr;
    }

    u64 const res = syscall2(NR_IO_URING_SETUP, n_entries, (u64)params);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        *fd = -1;
        switch (errno) {
        case EFAULT: {
            Backtrace::collect(err_bt);
            return IoUringSetupStatus::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return IoUringSetupStatus::EInval;
        }
        case EMFILE: {
            Backtrace::collect(err_bt);
            return IoUringSetupStatus::EMFile;
        }
        case ENFILE: {
            Backtrace::collect(err_bt);
            return IoUringSetupStatus::ENFile;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return IoUringSetupStatus::ENoMem;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return IoUringSetupStatus::EPerm;
        }
        case ENXIO: {
            Backtrace::collect(err_bt);
            return IoUringSetupStatus::ENXIo;
        }
        default: {
            Backtrace::collect(err_bt);
            return IoUringSetupStatus::UnexpectedErr;
        }
        }
    }

    *fd = (i32)res;
    return IoUringSetupStatus::Ok;
}

enum class [[nodiscard]] IoUringEnterStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAgain,
    EBadF,
    EBadFd,
    EBadR,
    EBusy,
    EExist,
    EInval,
    EFault,
    ENXIo,
    EOpNotSupp,
    EIntr,
    EOwnerDead,
};

inline IoUringEnterStatus io_uring_enter(Backtrace *_Nullable err_bt, i32 fd,
                                         u32 to_submit, u32 min_complete,
                                         u32 flags, void *_Nullable arg, u64 sz,
                                         u32 *n_submitted) {
    if (n_submitted == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return IoUringEnterStatus::Nullptr;
    }

    u64 const res = syscall6(NR_IO_URING_ENTER, (u64)fd, to_submit,
                             min_complete, flags, (u64)arg, sz);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        *n_submitted = U32_MAX;

        switch (errno) {
        case EAGAIN: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EAgain;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EBadF;
        }
        case EBADFD: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EBadFd;
        }
        case EBADR: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EBadR;
        }
        case EBUSY: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EBusy;
        }
        case EEXIST: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EExist;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EInval;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EFault;
        }
        case ENXIO: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::ENXIo;
        }
        case EOPNOTSUPP: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EOpNotSupp;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EIntr;
        }
        case EOWNERDEAD: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::EOwnerDead;
        }
        default: {
            Backtrace::collect(err_bt);
            return IoUringEnterStatus::UnexpectedErr;
        }
        }
    }

    *n_submitted = (u32)res;
    return IoUringEnterStatus::Ok;
}

enum class [[nodiscard]] IoUringRegisterStatus : u8_c {
    Ok = 0,
    UnexpectedErr,
    EAcces,
    EBadF,
    EBadFd,
    EBusy,
    EExist,
    EFault,
    EInval,
    EMFile,
    ENoMem,
    ENXIo,
    EOpNotSupp,
    ENoEnt,
};

inline IoUringRegisterStatus io_uring_register(Backtrace *_Nullable err_bt,
                                               i32 fd, u32 opcode,
                                               void const *_Nullable arg,
                                               u32 nr_args) {
    u64 const res =
        syscall4(NR_IO_URING_REGISTER, (u64)fd, opcode, (u64)arg, nr_args);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EACCES: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::EAcces;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::EBadF;
        }
        case EBADFD: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::EBadFd;
        }
        case EBUSY: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::EBusy;
        }
        case EEXIST: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::EExist;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::EInval;
        }
        case EMFILE: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::EMFile;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::ENoMem;
        }
        case ENXIO: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::ENXIo;
        }
        case EOPNOTSUPP: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::EOpNotSupp;
        }
        case ENOENT: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::ENoEnt;
        }
        default: {
            Backtrace::collect(err_bt);
            return IoUringRegisterStatus::UnexpectedErr;
        }
        }
    }
    return IoUringRegisterStatus::Ok;
}

enum class [[nodiscard]] UnlinkAtStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAcces,
    EBusy,
    EFault,
    EIo,
    EIsDir,
    ELoop,
    ENameTooLong,
    ENoEnt,
    ENoMem,
    ENotDir,
    EPerm,
    ERoFs,
    EBadF,
    EInval,
    ENotEmpty,
};

inline UnlinkAtStatus unlinkat(Backtrace *_Nullable err_bt, i32 dirfd,
                               u8 const *pathname, i32 flags) {
    if (pathname == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return UnlinkAtStatus::Nullptr;
    }

    u64 const res =
        syscall3(NR_UNLINKAT, (u64)dirfd, (u64)pathname, (u64)flags);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EACCES: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::EAcces;
        }
        case EBUSY: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::EBusy;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::EFault;
        }
        case EIO: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::EIo;
        }
        case EISDIR: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::EIsDir;
        }
        case ELOOP: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::ELoop;
        }
        case ENAMETOOLONG: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::ENameTooLong;
        }
        case ENOENT: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::ENoEnt;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::ENoMem;
        }
        case ENOTDIR: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::ENotDir;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::EPerm;
        }
        case EROFS: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::ERoFs;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::EBadF;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::EInval;
        }
        case ENOTEMPTY: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::ENotEmpty;
        }
        default: {
            Backtrace::collect(err_bt);
            return UnlinkAtStatus::UnexpectedErr;
        }
        }
    }

    return UnlinkAtStatus::Ok;
}

enum class [[nodiscard]] MkdirAtStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAcces,
    EBadF,
    EDQuot,
    EExist,
    EFault,
    EInval,
    ELoop,
    EMLink,
    ENameTooLong,
    ENoEnt,
    ENoMem,
    ENoSpc,
    ENotDir,
    EPerm,
    ERoFs,
    EOverflow,
};

inline MkdirAtStatus mkdirat(Backtrace *_Nullable err_bt, i32 dirfd,
                             u8 const *pathname, u32 mode) {
    if (pathname == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return MkdirAtStatus::Nullptr;
    }

    u64 const res = syscall3(NR_MKDIRAT, (u64)dirfd, (u64)pathname, (u64)mode);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EACCES: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::EAcces;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::EBadF;
        }
        case EDQUOT: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::EDQuot;
        }
        case EEXIST: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::EExist;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::EInval;
        }
        case ELOOP: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::ELoop;
        }
        case EMLINK: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::EMLink;
        }
        case ENAMETOOLONG: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::ENameTooLong;
        }
        case ENOENT: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::ENoEnt;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::ENoMem;
        }
        case ENOSPC: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::ENoSpc;
        }
        case ENOTDIR: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::ENotDir;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::EPerm;
        }
        case EROFS: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::ERoFs;
        }
        case EOVERFLOW: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::EOverflow;
        }
        default: {
            Backtrace::collect(err_bt);
            return MkdirAtStatus::UnexpectedErr;
        }
        }
    }

    return MkdirAtStatus::Ok;
}

enum class [[nodiscard]] LinkAtStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAcces,
    EDQuot,
    EExist,
    EFault,
    EIo,
    ELoop,
    EMLink,
    ENameTooLong,
    ENoEnt,
    ENoMem,
    ENoSpC,
    ENotDir,
    EPerm,
    ERoFs,
    EXDev,
    EBadF,
    EInval,
};

// linkat(2): create a hard link from `oldpath` to `newpath`. `oldpath` is
// interpreted relative to `olddirfd` and `newpath` relative to `newdirfd`
// (both may be AT_FDCWD). `flags` may be 0, AT_EMPTY_PATH or
// AT_SYMLINK_FOLLOW.
inline LinkAtStatus linkat(Backtrace *_Nullable err_bt, u8 const *oldpath,
                           i32 olddirfd, u8 const *newpath, i32 newdirfd,
                           i32 flags) {
    if (oldpath == nullptr || newpath == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LinkAtStatus::Nullptr;
    }

    u64 const res = syscall5(NR_LINKAT, (u64)olddirfd, (u64)oldpath,
                             (u64)newdirfd, (u64)newpath, (u64)flags);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EACCES: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::EAcces;
        }
        case EDQUOT: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::EDQuot;
        }
        case EEXIST: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::EExist;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::EFault;
        }
        case EIO: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::EIo;
        }
        case ELOOP: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::ELoop;
        }
        case EMLINK: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::EMLink;
        }
        case ENAMETOOLONG: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::ENameTooLong;
        }
        case ENOENT: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::ENoEnt;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::ENoMem;
        }
        case ENOSPC: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::ENoSpC;
        }
        case ENOTDIR: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::ENotDir;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::EPerm;
        }
        case EROFS: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::ERoFs;
        }
        case EXDEV: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::EXDev;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::EBadF;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::EInval;
        }
        default: {
            Backtrace::collect(err_bt);
            return LinkAtStatus::UnexpectedErr;
        }
        }
    }

    return LinkAtStatus::Ok;
}

enum class [[nodiscard]] RenameAt2Status : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAcces,
    EBusy,
    EDQuot,
    EFault,
    EInval,
    EIsDir,
    ELoop,
    EMLink,
    ENameTooLong,
    ENoEnt,
    ENoMem,
    ENoSpc,
    ENotDir,
    ENotEmpty,
    EExist,
    EPerm,
    ERoFs,
    EXDev,
    EBadF,
};

inline RenameAt2Status renameat2(Backtrace *_Nullable err_bt, i32 olddirfd,
                                 u8 const *oldpath, i32 newdirfd,
                                 u8 const *newpath, u32 flags) {
    if (oldpath == nullptr || newpath == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return RenameAt2Status::Nullptr;
    }

    u64 const res = syscall5(NR_RENAMEAT2, (u64)olddirfd, (u64)oldpath,
                             (u64)newdirfd, (u64)newpath, (u64)flags);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EACCES: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EAcces;
        }
        case EBUSY: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EBusy;
        }
        case EDQUOT: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EDQuot;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EInval;
        }
        case EISDIR: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EIsDir;
        }
        case ELOOP: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::ELoop;
        }
        case EMLINK: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EMLink;
        }
        case ENAMETOOLONG: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::ENameTooLong;
        }
        case ENOENT: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::ENoEnt;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::ENoMem;
        }
        case ENOSPC: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::ENoSpc;
        }
        case ENOTDIR: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::ENotDir;
        }
        case ENOTEMPTY: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::ENotEmpty;
        }
        case EEXIST: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EExist;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EPerm;
        }
        case EROFS: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::ERoFs;
        }
        case EXDEV: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EXDev;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::EBadF;
        }
        default: {
            Backtrace::collect(err_bt);
            return RenameAt2Status::UnexpectedErr;
        }
        }
    }

    return RenameAt2Status::Ok;
}

enum class [[nodiscard]] PReadStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAgain,
    EBadF,
    EFault,
    EIntr,
    EInval,
    EIo,
    EIsDir,
    ENXIo,
    EOverflow,
    ESPipe,
};

inline PReadStatus pread(Backtrace *_Nullable err_bt, i32 fd, u8 *buf,
                         u64 count, i64 offset, u64 *n_read) {
    if (n_read == nullptr || buf == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return PReadStatus::Nullptr;
    }

    u64 const res = syscall4(NR_PREAD64, (u64)fd, (u64)buf, count, (u64)offset);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        *n_read = U64_MAX;

        // don't need to handle these separately since they are the same value.
        static_assert(EAGAIN == EWOULDBLOCK);

        switch (errno) {
        case EAGAIN: {
            Backtrace::collect(err_bt);
            return PReadStatus::EAgain;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return PReadStatus::EBadF;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return PReadStatus::EFault;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return PReadStatus::EIntr;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return PReadStatus::EInval;
        }
        case EIO: {
            Backtrace::collect(err_bt);
            return PReadStatus::EIo;
        }
        case EISDIR: {
            Backtrace::collect(err_bt);
            return PReadStatus::EIsDir;
        }
        case ENXIO: {
            Backtrace::collect(err_bt);
            return PReadStatus::ENXIo;
        }
        case EOVERFLOW: {
            Backtrace::collect(err_bt);
            return PReadStatus::EOverflow;
        }
        case ESPIPE: {
            Backtrace::collect(err_bt);
            return PReadStatus::ESPipe;
        }
        default: {
            Backtrace::collect(err_bt);
            return PReadStatus::UnexpectedErr;
        }
        }
    }
    *n_read = res;
    return PReadStatus::Ok;
}

enum class [[nodiscard]] PWriteStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAgain,
    EBadF,
    EDestAddrReq,
    EDQuot,
    EFault,
    EFBig,
    EIntr,
    EInval,
    EIo,
    ENoSpc,
    EPerm,
    EPipe,
    ENXIo,
    EOverflow,
    ESPipe,
};

inline PWriteStatus pwrite(Backtrace *_Nullable err_bt, i32 fd, u8 const *buf,
                           u64 count, i64 offset, u64 *n_written) {
    if (n_written == nullptr || buf == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return PWriteStatus::Nullptr;
    }

    u64 const res =
        syscall4(NR_PWRITE64, (u64)fd, (u64)buf, count, (u64)offset);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        *n_written = U64_MAX;

        switch (errno) {
        case EAGAIN: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EAgain;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EBadF;
        }
        case EDESTADDRREQ: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EDestAddrReq;
        }
        case EDQUOT: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EDQuot;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EFault;
        }
        case EFBIG: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EFBig;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EIntr;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EInval;
        }
        case EIO: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EIo;
        }
        case ENOSPC: {
            Backtrace::collect(err_bt);
            return PWriteStatus::ENoSpc;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EPerm;
        }
        case EPIPE: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EPipe;
        }
        case ENXIO: {
            Backtrace::collect(err_bt);
            return PWriteStatus::ENXIo;
        }
        case EOVERFLOW: {
            Backtrace::collect(err_bt);
            return PWriteStatus::EOverflow;
        }
        case ESPIPE: {
            Backtrace::collect(err_bt);
            return PWriteStatus::ESPipe;
        }
        default: {
            Backtrace::collect(err_bt);
            return PWriteStatus::UnexpectedErr;
        }
        }
    }

    *n_written = res;
    return PWriteStatus::Ok;
}

enum class [[nodiscard]] LSeekStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EBadF,
    EInval,
    ENXIo,
    EOverflow,
    ESPipe,
};

inline LSeekStatus lseek(Backtrace *_Nullable err_bt, i32 fd, i64 offset,
                         i32 whence, i64 *new_offset) {
    if (new_offset == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return LSeekStatus::Nullptr;
    }

    u64 const res = syscall3(NR_LSEEK, (u64)fd, (u64)offset, (u64)whence);
    u64 const errno = errno_(res);

    if (errno != SUCCESS) [[unlikely]] {
        // Make the output invalid so callers can detect misuse if they
        // ignore the returned status.
        *new_offset = I64_MIN;

        switch (errno) {
        case EBADF: {
            Backtrace::collect(err_bt);
            return LSeekStatus::EBadF;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return LSeekStatus::EInval;
        }
        case ENXIO: {
            Backtrace::collect(err_bt);
            return LSeekStatus::ENXIo;
        }
        case EOVERFLOW: {
            Backtrace::collect(err_bt);
            return LSeekStatus::EOverflow;
        }
        case ESPIPE: {
            Backtrace::collect(err_bt);
            return LSeekStatus::ESPipe;
        }
        default: {
            Backtrace::collect(err_bt);
            return LSeekStatus::UnexpectedErr;
        }
        }
    }

    *new_offset = (i64)res;
    return LSeekStatus::Ok;
}

enum class [[nodiscard]] GetRandomStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EAgain,
    EFault,
    EIntr,
    EInval,
    ENoSys,
};

inline GetRandomStatus getrandom(Backtrace *_Nullable err_bt, u8 *buf, u64 size,
                                 u32 flags, u64 *n_read) {
    if (buf == nullptr || n_read == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return GetRandomStatus::Nullptr;
    }

    u64 const res = syscall3(NR_GETRANDOM, (u64)buf, size, (u64)flags);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        *n_read = U64_MAX;

        switch (errno) {
        case EAGAIN: {
            Backtrace::collect(err_bt);
            return GetRandomStatus::EAgain;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return GetRandomStatus::EFault;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return GetRandomStatus::EIntr;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return GetRandomStatus::EInval;
        }
        case ENOSYS: {
            Backtrace::collect(err_bt);
            return GetRandomStatus::ENoSys;
        }
        default: {
            Backtrace::collect(err_bt);
            return GetRandomStatus::UnexpectedErr;
        }
        }
    }

    *n_read = res;
    return GetRandomStatus::Ok;
}

enum class [[nodiscard]] FTruncateStatus : u8_c {
    Ok = 0,
    UnexpectedErr,
    EFBig,
    ENoSpc,
    EIntr,
    EInval,
    EIo,
    EPerm,
    ERoFs,
    ETxtBsy,
    EBadF,
};

inline FTruncateStatus ftruncate(Backtrace *_Nullable err_bt, i32 fildes,
                                 i64 length) {
    u64 const res = syscall2(NR_FTRUNCATE, (u64)fildes, (u64)length);
    u64 const errno = errno_(res);

    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EFBIG: {
            Backtrace::collect(err_bt);
            return FTruncateStatus::EFBig;
        }
        case ENOSPC: {
            Backtrace::collect(err_bt);
            return FTruncateStatus::ENoSpc;
        }
        case EINTR: {
            Backtrace::collect(err_bt);
            return FTruncateStatus::EIntr;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return FTruncateStatus::EInval;
        }
        case EIO: {
            Backtrace::collect(err_bt);
            return FTruncateStatus::EIo;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return FTruncateStatus::EPerm;
        }
        case EROFS: {
            Backtrace::collect(err_bt);
            return FTruncateStatus::ERoFs;
        }
        case ETXTBSY: {
            Backtrace::collect(err_bt);
            return FTruncateStatus::ETxtBsy;
        }
        case EBADF: {
            Backtrace::collect(err_bt);
            return FTruncateStatus::EBadF;
        }
        default: {
            Backtrace::collect(err_bt);
            return FTruncateStatus::UnexpectedErr;
        }
        }
    }

    return FTruncateStatus::Ok;
}

// internal trampoline to be used for sigaction impl.
// https://www.man7.org/linux/man-pages/man2/sigreturn.2.html
//
// It essentially just returns control back to the kernel.
__attribute__((naked, noreturn)) void sigreturn_() {
    __asm__ volatile("movq $15, %rax\n\t" // __NR_rt_sigreturn
                     "syscall\n\t"
                     "ud2\n\t");
}

enum class [[nodiscard]] SigActionStatus : u8_c {
    Ok = 0,
    UnexpectedErr,
    EFault,
    EInval,
};

inline SigActionStatus
sigaction(Backtrace *_Nullable err_bt, signal::SIG signum,
          signal::SigAction const *__restrict _Nullable act,
          signal::SigAction *__restrict _Nullable oldact) {
    signal::SigAction_ k_act;
    if (act != nullptr) {
        k_act = signal::SigAction_{
            .sa_sigaction = act->sigaction,
            .sa_mask = act->mask,
            .sa_flags = act->flags | signal::SA_RESTORER | signal::SA_SIGINFO,
            .sa_restorer = sigreturn_,
        };
    }
    signal::SigAction_ k_oldact;
    signal::SigAction_ const *new_ptr = (act == nullptr) ? nullptr : &k_act;
    signal::SigAction_ *old_ptr = (oldact == nullptr) ? nullptr : &k_oldact;
    u64 const res = syscall4(NR_RT_SIGACTION, u64{(u32)signum}, (u64)new_ptr,
                             (u64)old_ptr, sizeof(signal::SigSet));
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EFAULT: {
            Backtrace::collect(err_bt);
            return SigActionStatus::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return SigActionStatus::EInval;
        }
        default: {
            Backtrace::collect(err_bt);
            return SigActionStatus::UnexpectedErr;
        }
        }
    }

    if (oldact != nullptr) {
        *oldact = signal::SigAction{
            .sigaction = k_oldact.sa_sigaction,
            .mask = k_oldact.sa_mask,
            .flags = k_oldact.sa_flags,
        };
    }

    return SigActionStatus::Ok;
}

enum class [[nodiscard]] SigAltStackStatus : u8_c {
    Ok = 0,
    UnexpectedErr,
    EFault,
    EInval,
    ENoMem,
    EPerm,
};

inline SigAltStackStatus
sigaltstack(Backtrace *_Nullable err_bt,
            signal::Stack const *__restrict _Nullable ss,
            signal::Stack *__restrict _Nullable old_ss) {
    u64 const res = syscall2(NR_RT_SIGALTSTACK, (u64)ss, (u64)old_ss);
    u64 const errno = errno_(res);

    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EFAULT: {
            Backtrace::collect(err_bt);
            return SigAltStackStatus::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return SigAltStackStatus::EInval;
        }
        case ENOMEM: {
            Backtrace::collect(err_bt);
            return SigAltStackStatus::ENoMem;
        }
        case EPERM: {
            Backtrace::collect(err_bt);
            return SigAltStackStatus::EPerm;
        }
        default: {
            Backtrace::collect(err_bt);
            return SigAltStackStatus::UnexpectedErr;
        }
        }
    }

    return SigAltStackStatus::Ok;
}

// echo '#include <linux/prctl.h>' | gcc -E -dM -xc - | grep -E "PR_"
constexpr i32 PR_SET_PDEATHSIG = 1;

enum class [[nodiscard]] PrctlStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EInval,
};

inline PrctlStatus prctl(Backtrace *_Nullable err_bt, i32 option, u64 arg0,
                         u64 arg1, u64 arg2, u64 arg3, u64 *ret) {
    if (ret == nullptr) {
        Backtrace::collect(err_bt);
        return PrctlStatus::Nullptr;
    }

    u64 const res = syscall5(NR_PRCTL, (u64)option, arg0, arg1, arg2, arg3);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EINVAL: {
            Backtrace::collect(err_bt);
            return PrctlStatus::EInval;
        }
        default: {
            Backtrace::collect(err_bt);
            return PrctlStatus::UnexpectedErr;
        }
        }
    }

    *ret = res;
    return PrctlStatus::Ok;
}

// grep -n -A3 '^struct timeval' /usr/include/linux/time.h
// echo '#include <linux/types.h>' | gcc -E -xc - | grep -E
// 'typedef.*__kernel_(old_time_t|suseconds_t);' echo '#include <linux/types.h>'
// | gcc -E -xc - | grep -E 'typedef.*__kernel_long_t;'
extern "C" struct TimeVal {
    i64 tv_sec;
    i64 tv_usec;
};
static_assert(sizeof(TimeVal) == 16);
static_assert(alignof(TimeVal) == 8);

// grep -n -A8 '^struct itimerval' /usr/include/sys/time.h
extern "C" struct ITimerVal {
    TimeVal it_interval;
    TimeVal it_value;
};
static_assert(sizeof(ITimerVal) == 32);
static_assert(alignof(ITimerVal) == 8);
static_assert(__builtin_offsetof(ITimerVal, it_value) == 16);

// echo '#include <sys/resource.h>' | gcc -E -xc - | grep -A20 'struct rusage'
extern "C" struct RUsage {
    TimeVal ru_utime;
    TimeVal ru_stime;
    i64 ru_maxrss;
    i64 ru_ixrss;
    i64 ru_idrss;
    i64 ru_isrss;
    i64 ru_minflt;
    i64 ru_majflt;
    i64 ru_nswap;
    i64 ru_inblock;
    i64 ru_oublock;
    i64 ru_msgsnd;
    i64 ru_msgrcv;
    i64 ru_nsignals;
    i64 ru_nvcsw;
    i64 ru_nivcsw;
};
static_assert(sizeof(RUsage) == 144);
static_assert(alignof(RUsage) == 8);
static_assert(__builtin_offsetof(RUsage, ru_stime) == 16);
static_assert(__builtin_offsetof(RUsage, ru_maxrss) == 32);
static_assert(__builtin_offsetof(RUsage, ru_nivcsw) == 136);

enum class [[nodiscard]] GetRUsageStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EFault,
    EInval,
};

inline GetRUsageStatus getrusage(Backtrace *_Nullable err_bt, i32 who,
                                 RUsage *usage) {
    if (usage == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return GetRUsageStatus::Nullptr;
    }

    // Zero the output up front so a failing call never leaves the caller with
    // stale accounting data.
    __builtin_memset(usage, 0, sizeof(RUsage));

    u64 const res = syscall2(NR_GETRUSAGE, (u64)who, (u64)usage);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EFAULT: {
            Backtrace::collect(err_bt);
            return GetRUsageStatus::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return GetRUsageStatus::EInval;
        }
        default: {
            Backtrace::collect(err_bt);
            return GetRUsageStatus::UnexpectedErr;
        }
        }
    }

    return GetRUsageStatus::Ok;
}

enum class [[nodiscard]] SetITimerStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EFault,
    EInval,
};

// `new_value` is required: the kernel accepts a null pointer only as a
// deprecated misfeature that it warns about and intends to remove. A null
// `old_value` is documented and just skips the readback.
inline SetITimerStatus setitimer(Backtrace *_Nullable err_bt, i32 which,
                                 ITimerVal const *new_value,
                                 ITimerVal *_Nullable old_value) {
    if (new_value == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return SetITimerStatus::Nullptr;
    }

    u64 const res =
        syscall3(NR_SETITIMER, (u64)which, (u64)new_value, (u64)old_value);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        switch (errno) {
        case EFAULT: {
            Backtrace::collect(err_bt);
            return SetITimerStatus::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return SetITimerStatus::EInval;
        }
        default: {
            Backtrace::collect(err_bt);
            return SetITimerStatus::UnexpectedErr;
        }
        }
    }

    return SetITimerStatus::Ok;
}

// echo '#include <asm-generic/ioctl.h>' | gcc -E -dM -xc - | grep -E '^#define
// _IOC_' | sort
constexpr u64 IOC_NRSHIFT_ = 0;
constexpr u64 IOC_TYPESHIFT_ = 8;
constexpr u64 IOC_SIZESHIFT_ = 16;
constexpr u64 IOC_DIRSHIFT_ = 30;

// echo '#include <asm-generic/ioctl.h>' | gcc -E -dM -xc - | grep -E '^#define
// _IOC_(NONE|WRITE|READ)\b' | sort
constexpr u64 IOC_NONE_ = 0;
constexpr u64 IOC_WRITE_ = 1;
constexpr u64 IOC_READ_ = 2;

// grep -n -A4 '^#define _IOC(dir,type,nr,size)'
// /usr/include/asm-generic/ioctl.h
constexpr inline u32 IOC_(u32 dir, u32 type, u32 nr, u32 size) {
    return (dir << IOC_DIRSHIFT_) | (type << IOC_TYPESHIFT_) |
           (nr << IOC_NRSHIFT_) | (size << IOC_SIZESHIFT_);
}

// grep -n '^#define _IO(type,nr)' /usr/include/asm-generic/ioctl.h
constexpr inline u32 IO_(u32 type, u32 nr) {
    return IOC_(IOC_NONE_, type, nr, 0);
}

// grep -n '^#define _IOR(type' /usr/include/asm-generic/ioctl.h
constexpr inline u32 IOR_(u32 type, u32 nr, u32 size) {
    return IOC_(IOC_READ_, type, nr, size);
}

// grep -n '^#define _IOW(type' /usr/include/asm-generic/ioctl.h
constexpr inline u32 IOW_(u32 type, u32 nr, u32 size) {
    return IOC_(IOC_WRITE_, type, nr, size);
}

// grep -n '^#define _IOWR(type' /usr/include/asm-generic/ioctl.h
constexpr inline u32 IOWR_(u32 type, u32 nr, u32 size) {
    return IOC_(IOC_READ_ | IOC_WRITE_, type, nr, size);
}

// grep -n -E '^#define PERF_EVENT_IOC_(ENABLE|DISABLE|RESET)\b'
// /usr/include/linux/perf_event.h
constexpr u64 PERF_EVENT_IOC_ENABLE = IO_((u8)'$', 0);
constexpr u64 PERF_EVENT_IOC_DISABLE = IO_((u8)'$', 1);
constexpr u64 PERF_EVENT_IOC_RESET = IO_((u8)'$', 3);

// grep -n -E '^\s*PERF_IOC_FLAG_GROUP' /usr/include/linux/perf_event.h
constexpr u64 PERF_IOC_FLAG_GROUP = u64{1} << 0;

// echo '#include <linux/perf_event.h>' | gcc -E -xc - | grep -E
// 'PERF_FORMAT_(TOTAL_TIME_ENABLED|TOTAL_TIME_RUNNING|GROUP)\b'
constexpr u64 PERF_FORMAT_TOTAL_TIME_ENABLED = u64{1} << 0;
constexpr u64 PERF_FORMAT_TOTAL_TIME_RUNNING = u64{1} << 1;
constexpr u64 PERF_FORMAT_GROUP = u64{1} << 3;

enum class [[nodiscard]] IoCtlStatus : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    EBadF,
    EFault,
    EInval,
    ENotTy,
};

inline IoCtlStatus ioctl(Backtrace *_Nullable err_bt, i32 fd, u64 request,
                         u64 arg, i64 *ret) {
    if (ret == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return IoCtlStatus::Nullptr;
    }

    u64 const res = syscall3(NR_IOCTL, (u64)fd, request, arg);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        // The return value is only meaningful on success. Expose a sentinel
        // so a caller that ignores the status cannot use a stale value.
        *ret = -1;

        switch (errno) {
        case EBADF: {
            Backtrace::collect(err_bt);
            return IoCtlStatus::EBadF;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return IoCtlStatus::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return IoCtlStatus::EInval;
        }
        case ENOTTY: {
            Backtrace::collect(err_bt);
            return IoCtlStatus::ENotTy;
        }
        default: {
            Backtrace::collect(err_bt);
            return IoCtlStatus::UnexpectedErr;
        }
        }
    }

    *ret = (i64)res;
    return IoCtlStatus::Ok;
}

inline i32 getppid() { return (i32)syscall0(NR_GETPPID); }

inline i32 gettid() { return (i32)syscall0(NR_GETTID); }

// grep -n -A18 'DT_UNKNOWN = 0' /usr/include/dirent.h
constexpr u8 DT_UNKNOWN = 0;
constexpr u8 DT_FIFO = 1;
constexpr u8 DT_CHR = 2;
constexpr u8 DT_DIR = 4;
constexpr u8 DT_BLK = 6;
constexpr u8 DT_REG = 8;
constexpr u8 DT_LNK = 10;
constexpr u8 DT_SOCK = 12;
constexpr u8 DT_WHT = 14;

extern "C" struct LinuxDirent64Header {
    u64 d_ino;
    i64 d_off;
    u16 d_reclen;
    u8 d_type;
    // d_name is a null terminated string that comes directly after the fixed
    // header.
    //
    // Header can be read by doing memcpy(&my_header, ptr, 19);
    // Pay attention that sizeof(LinuxDirent64Header) != 19 because there is
    // padding.
    //
    // d_name can be read by doing strlen from the end of the header (position
    // 19) and using Slice::init(&ptr[19], strlen(&ptr[19]));
    //
    // The next header is located at <start_position_of_this_header> + d_reclen
};
constexpr u64 LINUX_DIRENT64_HEADER_SIZE = 19;
static_assert(alignof(LinuxDirent64Header) == 8);

enum class [[nodiscard]] GetDents64Status : u8_c {
    Ok = 0,
    Nullptr,
    UnexpectedErr,
    UnalignedBuf,
    EBadF,
    EFault,
    EInval,
    ENoEnt,
    ENotDir,
};

inline GetDents64Status getdents64(Backtrace *_Nullable err_bt, i32 fd, u8 *buf,
                                   u64 count, u64 *n_read) {
    if (buf == nullptr || n_read == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return GetDents64Status::Nullptr;
    }

    if (!__builtin_is_aligned(buf, alignof(LinuxDirent64Header))) [[unlikely]] {
        Backtrace::collect(err_bt);
        return GetDents64Status::UnalignedBuf;
    }

    count = min_u64(count, I32_MAX);

    u64 const res = syscall3(NR_GETDENTS64, (u64)fd, (u64)buf, count);
    u64 const errno = errno_(res);
    if (errno != SUCCESS) [[unlikely]] {
        *n_read = U64_MAX;

        switch (errno) {
        case EBADF: {
            Backtrace::collect(err_bt);
            return GetDents64Status::EBadF;
        }
        case EFAULT: {
            Backtrace::collect(err_bt);
            return GetDents64Status::EFault;
        }
        case EINVAL: {
            Backtrace::collect(err_bt);
            return GetDents64Status::EInval;
        }
        case ENOENT: {
            Backtrace::collect(err_bt);
            return GetDents64Status::ENoEnt;
        }
        case ENOTDIR: {
            Backtrace::collect(err_bt);
            return GetDents64Status::ENotDir;
        }
        default: {
            Backtrace::collect(err_bt);
            return GetDents64Status::UnexpectedErr;
        }
        }
    }

    *n_read = res;
    return GetDents64Status::Ok;
}

} // namespace sys

} // namespace zx

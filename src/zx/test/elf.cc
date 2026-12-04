import zx;

using namespace zx;

static void assert_line_info(Backtrace *err_bt,
                             elf_debug_line::DebugLine const *debug_line,
                             u64 pc, char const *file_path, u16 line_no,
                             u16 column_no) {
    elf_debug_line::DebugLine::LineInfo info;
    assert_with_trace(elf_debug_line::Status::Ok ==
                          debug_line->get_line_info(err_bt, pc, &info),
                      err_bt);

    CString const expected = CString::init_unsafe(file_path);
    assert(info.file_path.len() == expected.len());
    assert(info.file_path.as_slice().memcmp_unsafe(expected.as_slice()) == 0);
    assert(info.line_no == line_no);
    assert(info.column_no == column_no);
}

static void assert_no_line_info(Backtrace *err_bt,
                                elf_debug_line::DebugLine const *debug_line,
                                u64 pc) {
    elf_debug_line::DebugLine::LineInfo info;
    assert(elf_debug_line::Status::Fail ==
           debug_line->get_line_info(err_bt, pc, &info));
}

static void test_get_line_info_dummy() {
    Backtrace err = Backtrace::init();

    CString file_paths[] = {
        CString::init_unsafe("/a.cc"),
        CString::init_unsafe("/b.cc"),
    };

    elf_debug_line::DebugLine::Row rows[] = {
        {.pc_begin = 0x1000, .pc_end = 0x1010},
        {.pc_begin = 0x1010, .pc_end = 0x1020},
        {.pc_begin = 0x2000, .pc_end = 0x2010},
        {.pc_begin = 0x3000, .pc_end = 0x3001},
        {.pc_begin = 0x4000, .pc_end = 0x4100},
    };

    elf_debug_line::DebugLine::RowInfo row_infos[] = {
        {.file_no = 0, .line_no = 10, .column_no = 1},
        {.file_no = 1, .line_no = 20, .column_no = 2},
        {.file_no = 0, .line_no = 30, .column_no = 3},
        {.file_no = 1, .line_no = 40, .column_no = 4},
        {.file_no = 0, .line_no = 50, .column_no = 5},
    };

    elf_debug_line::DebugLine const debug_line = {
        .file_paths = Slice<CString>::init_unsafe(file_paths, 2),
        .rows = Slice<elf_debug_line::DebugLine::Row>::init_unsafe(rows, 5),
        .row_infos = Slice<elf_debug_line::DebugLine::RowInfo>::init_unsafe(
            row_infos, 5),
    };

    // Below all rows.
    assert_no_line_info(&err, &debug_line, 0);
    assert_no_line_info(&err, &debug_line, 0xfff);

    // First row, including its last byte.
    assert_line_info(&err, &debug_line, 0x1000, "/a.cc", 10, 1);
    assert_line_info(&err, &debug_line, 0x100f, "/a.cc", 10, 1);

    // Adjacent rows: the boundary belongs to the second row.
    assert_line_info(&err, &debug_line, 0x1010, "/b.cc", 20, 2);
    assert_line_info(&err, &debug_line, 0x101f, "/b.cc", 20, 2);

    // Gaps between rows must not resolve to either neighbor.
    assert_no_line_info(&err, &debug_line, 0x1020);
    assert_no_line_info(&err, &debug_line, 0x1fff);

    // Third row.
    assert_line_info(&err, &debug_line, 0x2000, "/a.cc", 30, 3);
    assert_line_info(&err, &debug_line, 0x200f, "/a.cc", 30, 3);
    assert_no_line_info(&err, &debug_line, 0x2010);
    assert_no_line_info(&err, &debug_line, 0x2fff);

    // One-byte row.
    assert_line_info(&err, &debug_line, 0x3000, "/b.cc", 40, 4);
    assert_no_line_info(&err, &debug_line, 0x3001);
    assert_no_line_info(&err, &debug_line, 0x3fff);

    // Last row and past the end.
    assert_line_info(&err, &debug_line, 0x4000, "/a.cc", 50, 5);
    assert_line_info(&err, &debug_line, 0x40ff, "/a.cc", 50, 5);
    assert_no_line_info(&err, &debug_line, 0x4100);
    assert_no_line_info(&err, &debug_line, U64_MAX);

    // No rows at all.
    elf_debug_line::DebugLine const empty_debug_line = {
        .file_paths = Slice<CString>::init_unsafe(file_paths, 2),
        .rows = Slice<elf_debug_line::DebugLine::Row>::init_unsafe(rows, 0),
        .row_infos = Slice<elf_debug_line::DebugLine::RowInfo>::init_unsafe(
            row_infos, 0),
    };
    assert_no_line_info(&err, &empty_debug_line, 0);
    assert_no_line_info(&err, &empty_debug_line, 0x1000);
    assert_no_line_info(&err, &empty_debug_line, U64_MAX);
}

#ifdef ZX_DEBUG_INFO

// The program entry point, defined in the asm folder. Used to check that raw
// assembly sources get line info.
extern "C" void _start();

// The address that main returns to after collect_trace is called. This gives
// the test a known PC in this file, independent of how the backtrace walker
// handles the test helper's own frame.
static u64 g_return_pc = 0;

__attribute__((noinline)) static void collect_trace(Backtrace *bt) {
    g_return_pc = (u64)__builtin_return_address(0);
    Backtrace::collect(bt);
}

static bool contains(Slice<u8> haystack, Slice<u8> needle) {
    if (needle.len() > haystack.len()) {
        return false;
    }

    for (u64 i = 0; i + needle.len() <= haystack.len(); i++) {
        if (haystack.slice_unsafe(i, needle.len()).memcmp_unsafe(needle) == 0) {
            return true;
        }
    }

    return false;
}

int main() {
    test_get_line_info_dummy();

    constexpr u64 MEM_CAP = u64{1} << 25;

    Backtrace err = Backtrace::init();

    // Allocate the parse arenas directly instead of using page_alloc, so this
    // test also works on machines with a low RLIMIT_MEMLOCK.
    u8 *mem = nullptr;
    assert_with_trace(
        sys::MMapStatus::Ok ==
            sys::mmap(&err, nullptr, MEM_CAP, sys::PROT_READ | sys::PROT_WRITE,
                      sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1, 0, &mem),
        &err);

    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(mem, MEM_CAP / 2));
    Alloc tmp_alloc =
        Alloc::init(SliceMut<u8>::init_unsafe(&mem[MEM_CAP / 2], MEM_CAP / 2));

    SliceMut<u8> self_exe;
    assert_with_trace(io::ReadFileStatus::Ok ==
                          io::read_file(&err,
                                        CString::init_unsafe("/proc/self/exe"),
                                        16, &alloc, &self_exe),
                      &err);
    assert(self_exe.len() > 64);

    Slice<u8> const exe = self_exe.as_const();
    assert(exe.read_unsafe(0) == 0x7f);
    assert(exe.read_unsafe(1) == 'E');
    assert(exe.read_unsafe(2) == 'L');
    assert(exe.read_unsafe(3) == 'F');

    elf::File file;
    assert_with_trace(
        elf::Status::Ok == elf::File::init(&err, &alloc, exe, &file), &err);

    elf::Section debug_line_section;
    assert_with_trace(
        elf::Status::Ok ==
            file.get_section(&err,
                             CString::init_unsafe(".debug_line").as_slice(),
                             &debug_line_section),
        &err);

    elf::Section debug_line_str_section;
    assert_with_trace(
        elf::Status::Ok ==
            file.get_section(&err,
                             CString::init_unsafe(".debug_line_str").as_slice(),
                             &debug_line_str_section),
        &err);

    elf_debug_line::DebugLine debug_line;
    assert_with_trace(elf_debug_line::Status::Ok ==
                          elf_debug_line::DebugLine::init(
                              &err, &alloc, &tmp_alloc, debug_line_section.body,
                              debug_line_str_section.body, &debug_line),
                      &err);

    assert(debug_line.file_paths.len() > 0);
    assert(debug_line.rows.len() > 0);
    assert(debug_line.rows.len() == debug_line.row_infos.len());

    // Tombstone sequences from dead-stripped functions must be filtered out.
    for (u64 i = 0; i < debug_line.rows.len(); i++) {
        elf_debug_line::DebugLine::Row const row =
            debug_line.rows.read_unsafe(i);
        assert(row.pc_begin > 0);
        assert(row.pc_begin < row.pc_end);
    }

    elf_debug_line::DebugLine::LineInfo tombstone_info;
    assert(elf_debug_line::Status::Fail ==
           debug_line.get_line_info(nullptr, 0, &tombstone_info));

    Backtrace bt = Backtrace::init();
    collect_trace(&bt);

    u64 resolved_count = 0;
    for (u64 i = 0; i < Backtrace::LEN; i++) {
        u64 const pc = bt.program_counters[i];
        if (pc == 0) {
            break;
        }

        elf_debug_line::DebugLine::LineInfo info;
        if (elf_debug_line::Status::Ok ==
            debug_line.get_line_info(&err, pc, &info)) {
            resolved_count++;
        }
    }
    assert(resolved_count > 0);

    // main's call site must resolve to this file.
    elf_debug_line::DebugLine::LineInfo self_info;
    assert_with_trace(elf_debug_line::Status::Ok ==
                          debug_line.get_line_info(
                              &err, sub_unsafe_u64(g_return_pc, 1), &self_info),
                      &err);
    assert(contains(self_info.file_path.as_slice(),
                    CString::init_unsafe("elf.cc").as_slice()));

    // Raw assembly that lives in the asm folder must also get line info. This
    // is what makes stack traces point into the .s files.
    elf_debug_line::DebugLine::LineInfo start_info;
    assert_with_trace(
        elf_debug_line::Status::Ok ==
            debug_line.get_line_info(&err, (u64)&_start, &start_info),
        &err);
    assert(contains(start_info.file_path.as_slice(),
                    CString::init_unsafe("asm/start.s").as_slice()));

    assert_with_trace(sys::MMapStatus::Ok == sys::munmap(&err, mem, MEM_CAP),
                      &err);

    return 0;
}

#else // ifdef ZX_DEBUG_INFO

int main() {
    test_get_line_info_dummy();
    return 0;
}

#endif // ifdef ZX_DEBUG_INFO

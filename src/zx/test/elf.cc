import zx;

using namespace zx;

#ifdef ZX_DEBUG_INFO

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

    assert_with_trace(sys::MMapStatus::Ok == sys::munmap(&err, mem, MEM_CAP),
                      &err);

    return 0;
}

#else // ifdef ZX_DEBUG_INFO

int main() { return 0; }

#endif // ifdef ZX_DEBUG_INFO

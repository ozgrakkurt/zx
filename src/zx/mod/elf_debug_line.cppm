export module zx:elf_debug_line;
import :backtrace;
import :def;
import :arith;
import :slice;
import :alloc;
import :leb128;
import :cursor;
import :list;
import :fmt;

export namespace zx {

namespace elf_debug_line {

// These are defined in the DWARF5 spec. Can search by name in there and should
// find the tables that define them.
constexpr u8 DW_LNCT_path = 0x1;
constexpr u8 DW_LNCT_directory_index = 0x2;
constexpr u8 DW_FORM_string = 0x08;
constexpr u8 DW_FORM_udata = 0x0f;
constexpr u8 DW_FORM_strp = 0x0e;
constexpr u8 DW_FORM_line_strp = 0x1f;
constexpr u8 DW_FORM_data16 = 0x1e;

// Line number standard op codes
constexpr u8 DW_LNS_copy = 0x01;
constexpr u8 DW_LNS_advance_pc = 0x02;
constexpr u8 DW_LNS_advance_line = 0x03;
constexpr u8 DW_LNS_set_file = 0x04;
constexpr u8 DW_LNS_set_column = 0x05;
constexpr u8 DW_LNS_negate_stmt = 0x06;
constexpr u8 DW_LNS_set_basic_block = 0x07;
constexpr u8 DW_LNS_const_add_pc = 0x08;
constexpr u8 DW_LNS_fixed_advance_pc = 0x09;
constexpr u8 DW_LNS_set_prologue_end = 0x0a;
constexpr u8 DW_LNS_set_epilogue_begin = 0x0b;
constexpr u8 DW_LNS_set_isa = 0x0c;

// Line number extended op codes
constexpr u8 DW_LNE_end_sequence = 0x01;
constexpr u8 DW_LNE_set_address = 0x02;
constexpr u8 DW_LNE_reserved_ = 0x03;
constexpr u8 DW_LNE_set_discriminator = 0x04;
constexpr u8 DW_LNE_lo_user = 0x80;
constexpr u8 DW_LNE_hi_user = 0xff;

enum class [[nodiscard]] Status : u8_c {
    Ok = 0,
    Fail,
};

inline Status read_uleb128(Backtrace *_Nullable err_bt, Cursor *input,
                           u64 *out) {
    if (input == nullptr || out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::Fail;
    }

    u64 offset = input->offset();
    Slice<u8> buf = input->buf();

    if (leb128::DecodeStatus::Ok !=
        leb128::decode_u64(err_bt, buf, &offset, out)) [[unlikely]] {
        return Status::Fail;
    }

    if (Cursor::Status::Ok != input->seek(err_bt, offset)) [[unlikely]] {
        return Status::Fail;
    }

    return Status::Ok;
}

inline Status read_sleb128(Backtrace *_Nullable err_bt, Cursor *input,
                           i64 *out) {
    if (input == nullptr || out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::Fail;
    }

    u64 offset = input->offset();
    Slice<u8> buf = input->buf();

    if (leb128::DecodeStatus::Ok !=
        leb128::decode_i64(err_bt, buf, &offset, out)) [[unlikely]] {
        return Status::Fail;
    }

    if (Cursor::Status::Ok != input->seek(err_bt, offset)) [[unlikely]] {
        return Status::Fail;
    }

    return Status::Ok;
}

inline Status checked_strlen(Backtrace *_Nullable err_bt, u8 const *str,
                             u64 max_len, u64 *len) {
    if (str == nullptr || len == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::Fail;
    }

    for (u64 i = 0; i < max_len; i++) {
        if (str[i] == 0) {
            *len = i;
            return Status::Ok;
        }
    }

    Backtrace::collect(err_bt);
    return Status::Fail;
}

struct DebugLine {
    struct Sequence {
        u64 pc_begin;
        u64 pc_end;
    };

    struct Row {
        u64 pc;
        u16 file_no;
        u16 line_no;
        u16 column_no;
    };

    Slice<CString> file_paths;
    Slice<Row> rows;
    Slice<Sequence> sequences;
    // array[sequence_idx] = (index of the last row in sequence) + 1
    Slice<u32> sequence_ends;

    // Parses the directory_path and file_path section of the compilation unit
    // header.
    //
    // Pushes the found paths into the global `file_path` list.
    //
    // Returns file_path_map which maps local file_no register values to global
    // `file_paths` index. For example, if we are executing a debug_line program
    // and file_no register has value 69. We can map that index to a global
    // index by doing file_path_map[69], then we can write the global index to a
    // InfoRow.
    //
    // Return slice is allocated using tmp_alloc.
    //
    // Regular alloc is only used for allocating the individual file paths that
    // go into the global `file_paths` list.
    //
    // Lifetimes of paths might be tied to debug_line_str data too.
    inline static Status
    parse_filepaths(Backtrace *_Nullable err_bt, Alloc *alloc, Alloc *tmp_alloc,
                    Slice<u8> debug_line_str, Cursor *input,
                    List<CString> *file_paths, Slice<u16> *out) {
        if (alloc == nullptr || tmp_alloc == nullptr || input == nullptr ||
            file_paths == nullptr || out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        if (alloc == tmp_alloc) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        bool overflow = false;

        SliceMut<Slice<u8>> directory_paths;
        {
            u8 directory_entry_format_count = 0;
            if (Cursor::Status::Ok !=
                input->read<u8>(err_bt, &directory_entry_format_count))
                [[unlikely]] {
                return Status::Fail;
            }
            if (directory_entry_format_count != 1) [[unlikely]] {
                Backtrace::collect(err_bt);
                return Status::Fail;
            }

            u64 def_content_type = 0;
            if (Status::Ok != read_uleb128(err_bt, input, &def_content_type)) {
                return Status::Fail;
            }

            u64 def_form_code = 0;
            if (Status::Ok != read_uleb128(err_bt, input, &def_form_code)) {
                return Status::Fail;
            }

            if (def_content_type != DW_LNCT_path) [[unlikely]] {
                Backtrace::collect(err_bt);
                return Status::Fail;
            }

            if (def_form_code != DW_FORM_line_strp) [[unlikely]] {
                Backtrace::collect(err_bt);
                return Status::Fail;
            }

            u64 directories_count = 0;
            if (Status::Ok != read_uleb128(err_bt, input, &directories_count))
                [[unlikely]] {
                return Status::Fail;
            }

            if (AllocStatus::Ok !=
                tmp_alloc->alloc<Slice<u8>>(err_bt, directories_count,
                                            &directory_paths)) [[unlikely]] {
                return Status::Fail;
            }

            for (u64 i = 0; i < directories_count; i++) {
                u32 offset = 0;

                if (Cursor::Status::Ok != input->read<u32>(err_bt, &offset))
                    [[unlikely]] {
                    return Status::Fail;
                }

                if (offset >= debug_line_str.len()) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }

                u8 const *start = nullptr;
                if (SliceStatus::Ok !=
                    debug_line_str.offset(err_bt, offset, &start))
                    [[unlikely]] {
                    return Status::Fail;
                }

                // obviously safe because of the above checks
                u64 const len_left =
                    sub_unsafe_u64(debug_line_str.len(), offset);

                u64 len = 0;
                if (Status::Ok != checked_strlen(err_bt, start, len_left, &len))
                    [[unlikely]] {
                    return Status::Fail;
                }

                Slice<u8> dir_path = Slice<u8>::init_unsafe(start, len);

                // a directory path can't be empty
                if (dir_path.len() == 0) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }

                directory_paths.write_unsafe(i, dir_path);
            }
        }

        // should at least have the base absolute path at 0 index
        if (directory_paths.len() == 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        // first directory path should be absolute
        //
        // The read_unsafe are safe because we checked that the length is at
        // least one right above,
        //     and we don't allow empty paths so any path will at least have one
        //     character.
        if (directory_paths.read_unsafe(0).read_unsafe(0) != '/') [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        for (u64 i = 1; i < directory_paths.len(); i++) {
            // Rest of the paths should be relative.
            //
            // read_unsafe(0) is safe because we don't allow empty paths at all.
            if (directory_paths.read_unsafe(i).read_unsafe(0) == '/')
                [[unlikely]] {
                Backtrace::collect(err_bt);
                return Status::Fail;
            }
        }

        for (u64 i = 0; i < directory_paths.len(); i++) {
            Slice<u8> path = directory_paths.read_unsafe(i);
            u64 const last_idx = sub_u64(path.len(), 1, &overflow);
            if (overflow) [[unlikely]] {
                Backtrace::collect(err_bt);
                return Status::Fail;
            }
            // none of these should end with a '/'.
            // this is important as we assume this while cancatenating them.
            if (path.read_unsafe(last_idx) == '/') [[unlikely]] {
                Backtrace::collect(err_bt);
                return Status::Fail;
            }
        }

        // maps local file_path index to global file path index
        // so if line number program state's `file` register is set to 69
        // then we can do file_paths[file_path_map[69]] to access the actual
        // path string.
        //
        // Practically we will use file_path_map[69] to record it as
        // InfoRow.file_no into the global InfoRow list.
        SliceMut<u16> file_path_map;
        {
            u8 file_name_entry_format_count = 0;
            if (Cursor::Status::Ok !=
                input->read<u8>(err_bt, &file_name_entry_format_count))
                [[unlikely]] {
                return Status::Fail;
            }
            if (file_name_entry_format_count < 2) [[unlikely]] {
                Backtrace::collect(err_bt);
                return Status::Fail;
            }

            // file path
            {
                u64 def_content_type = 0;
                if (Status::Ok !=
                    read_uleb128(err_bt, input, &def_content_type))
                    [[unlikely]] {
                    return Status::Fail;
                }
                u64 def_form_code = 0;
                if (Status::Ok != read_uleb128(err_bt, input, &def_form_code))
                    [[unlikely]] {
                    return Status::Fail;
                }

                if (def_content_type != DW_LNCT_path) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                if (def_form_code != DW_FORM_line_strp) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
            }

            // directory index
            {
                u64 def_content_type = 0;
                if (Status::Ok !=
                    read_uleb128(err_bt, input, &def_content_type))
                    [[unlikely]] {
                    return Status::Fail;
                }
                u64 def_form_code = 0;
                if (Status::Ok != read_uleb128(err_bt, input, &def_form_code))
                    [[unlikely]] {
                    return Status::Fail;
                }

                if (def_content_type != DW_LNCT_directory_index) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                if (def_form_code != DW_FORM_udata) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
            }

            // safe because it is checked above to be at least 2.
            u8 const num_unknown_formats =
                sub_unsafe_u8(file_name_entry_format_count, 2);

            u8 unk_formats[16];
            constexpr u64 N_UNK_FMT_SLOTS =
                sizeof(unk_formats) / sizeof(unk_formats[0]);

            // we can't handle this many unknown formats
            if (num_unknown_formats > N_UNK_FMT_SLOTS) [[unlikely]] {
                Backtrace::collect(err_bt);
                return Status::Fail;
            }

            // we will just read and parse these even though we don't care about
            // them,
            //   this is because we want to skip them and their size depends on
            //   their format.
            for (u8 i = 0; i < num_unknown_formats; i++) {
                u64 def_content_type = 0;
                if (Status::Ok !=
                    read_uleb128(err_bt, input, &def_content_type))
                    [[unlikely]] {
                    return Status::Fail;
                }
                u64 def_form_code = 0;
                if (Status::Ok != read_uleb128(err_bt, input, &def_form_code))
                    [[unlikely]] {
                    return Status::Fail;
                }
                // don't care about content type as we will just skip this one.
                // we care about form code since that determines the size.
                (void)def_content_type;

                // we just push them as u8 then we will switch on it to
                // determine the size.
                overflow = false;
                unk_formats[i] = u64_to_u8(def_form_code, &overflow);
                if (overflow) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
            }

            u64 file_names_count = 0;
            if (Status::Ok != read_uleb128(err_bt, input, &file_names_count))
                [[unlikely]] {
                return Status::Fail;
            }

            if (AllocStatus::Ok !=
                tmp_alloc->alloc<u16>(err_bt, file_names_count, &file_path_map))
                [[unlikely]] {
                return Status::Fail;
            }

            for (u64 file_name_index = 0; file_name_index < file_names_count;
                 file_name_index++) {
                u32 offset = 0;
                if (Cursor::Status::Ok != input->read<u32>(err_bt, &offset))
                    [[unlikely]] {
                    return Status::Fail;
                }

                u64 directory_index = 0;
                if (Status::Ok != read_uleb128(err_bt, input, &directory_index))
                    [[unlikely]] {
                    return Status::Fail;
                }

                // skip the unknown stuff
                for (u64 j = 0; j < num_unknown_formats; j++) {
                    switch (unk_formats[j]) {
                    case DW_FORM_line_strp: {
                        u32 dummy = 0;
                        if (Cursor::Status::Ok !=
                            input->read<u32>(err_bt, &dummy)) [[unlikely]] {
                            return Status::Fail;
                        }
                        break;
                    }
                    case DW_FORM_data16: {
                        if (Cursor::Status::Ok != input->skip(err_bt, 16))
                            [[unlikely]] {
                            return Status::Fail;
                        }
                        break;
                    }
                    default: {
                        // We don't expect to get any other formats other than
                        // the above for now. We can implement new formats above
                        // if we start getting here while parsing.
                        Backtrace::collect(err_bt);
                        return Status::Fail;
                    }
                    }
                }

                if (offset >= debug_line_str.len()) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                u8 const *start = nullptr;
                if (SliceStatus::Ok !=
                    debug_line_str.offset(err_bt, offset, &start))
                    [[unlikely]] {
                    return Status::Fail;
                }
                assert_dev(start != nullptr);

                // safe because of the checks above.
                u64 const len_left =
                    sub_unsafe_u64(debug_line_str.len(), offset);

                u64 len = 0;
                if (Status::Ok != checked_strlen(err_bt, start, len_left, &len))
                    [[unlikely]] {
                    return Status::Fail;
                }

                // safe since we know start isn't nullptr, we get it using safe
                // offset method from Slice
                CString path_cstr = CString::init_unsafe((char const *)start);

                // sanity check
                if (path_cstr.len() != len) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }

                Slice<u8> path = path_cstr.as_slice();
                // can't be empty
                if (path.len() == 0) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }

                bool const is_absolute = path.read_unsafe(0) == '/';

                CString abs_file_path;
                if (is_absolute) {
                    // should be 0 for absolute paths
                    if (directory_index != 0) [[unlikely]] {
                        Backtrace::collect(err_bt);
                        return Status::Fail;
                    }

                    abs_file_path = path_cstr;
                } else {
                    // need to create an absolute path manually using
                    // the three parts BASE_COMPILATION_DIR + DIRECTORY + FILE

                    // this can't be 0 as 0 is the base compilation directory
                    // path.
                    if (directory_index == 0) [[unlikely]] {
                        Backtrace::collect(err_bt);
                        return Status::Fail;
                    }

                    if (directory_paths.len() == 0) [[unlikely]] {
                        Backtrace::collect(err_bt);
                        return Status::Fail;
                    }

                    Slice<u8> base = directory_paths.read_unsafe(0);
                    Slice<u8> dir;
                    if (SliceStatus::Ok !=
                        directory_paths.read(err_bt, directory_index, &dir))
                        [[unlikely]] {
                        return Status::Fail;
                    }

                    // 3 is because we have a format like `base / dir / path
                    // NULL_BYTE` 2 for slashes one for the null byte.
                    u64 const needed_len = add_u64(
                        add_u64(base.len(), 3, &overflow),
                        add_u64(dir.len(), path.len(), &overflow), &overflow);
                    if (overflow) [[unlikely]] {
                        Backtrace::collect(err_bt);
                        return Status::Fail;
                    }

                    SliceMut<u8> abs_p;
                    if (AllocStatus::Ok !=
                        alloc->alloc<u8>(err_bt, needed_len, &abs_p))
                        [[unlikely]] {
                        return Status::Fail;
                    }
                    Fmt fmt = Fmt::init(abs_p);
                    bool fmt_overflow = false;

                    fmt.push_str(base, &fmt_overflow);
                    fmt.push_char('/', &fmt_overflow);
                    fmt.push_str(dir, &fmt_overflow);
                    fmt.push_char('/', &fmt_overflow);
                    fmt.push_str(path, &fmt_overflow);
                    fmt.push_char(0, &fmt_overflow);

                    if (fmt_overflow) [[unlikely]] {
                        Backtrace::collect(err_bt);
                        return Status::Fail;
                    }

                    abs_file_path =
                        CString::init_unsafe((char const *)fmt.written().ptr());

                    // Length doesn't include the NULL (0) terminator at the end
                    // so expect it to equal needed_len-1;
                    if (abs_file_path.len() != sub_unsafe_u64(needed_len, 1))
                        [[unlikely]] {
                        Backtrace::collect(err_bt);
                        return Status::Fail;
                    }
                }

                bool found = false;
                u16 global_idx = 0;
                // Try to find an existing path in the global file paths before
                // we add a new one.
                for (u64 j = 0; j < file_paths->n_written(); j++) {
                    Slice<u8> other =
                        file_paths->written().read_unsafe(j).as_slice();

                    if (other.len() == abs_file_path.as_slice().len() &&
                        other.memcmp_unsafe(abs_file_path.as_slice()) == 0) {
                        global_idx = u64_to_u16(j, &overflow);
                        if (overflow) [[unlikely]] {
                            Backtrace::collect(err_bt);
                            return Status::Fail;
                        }
                        found = true;
                        break;
                    }
                }

                if (found) {
                    // just use the global index we found
                    file_path_map.write_unsafe(file_name_index, global_idx);
                } else {
                    // push a new path to global list and use that index.
                    u64 const w_idx = file_paths->n_written();
                    if (ListPushStatus::Ok !=
                        file_paths->push(err_bt, abs_file_path)) [[unlikely]] {
                        return Status::Fail;
                    }
                    u16 const new_global_idx = u64_to_u16(w_idx, &overflow);
                    if (overflow) [[unlikely]] {
                        Backtrace::collect(err_bt);
                        return Status::Fail;
                    }
                    file_path_map.write_unsafe(file_name_index, new_global_idx);
                }
            }
        }

        *out = file_path_map.as_const();
        return Status::Ok;
    }

    struct RunArgs {
        Cursor *input;
        List<Sequence> *sequences;
        List<u32> *sequence_ends;
        List<Row> *rows;
        Slice<u16> file_path_map;
        u64 expected_unit_end_offset;
        i8 line_base;
        u8 line_range;
        u8 opcode_base;
        u8 minimum_instruction_length;
    };

    struct RunState {
        u64 address;
        u16 column;
        u16 line;
        u16 file;

        inline static RunState init() {
            return RunState{
                .address = 0,
                .column = 0,
                .line = 1,
                .file = 1,
            };
        }
    };

    inline static Status push_row_(Backtrace *_Nullable err_bt, RunArgs args,
                                   RunState state) {
        if (args.file_path_map.ptr() == nullptr || args.rows == nullptr)
            [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u16 file_no = 0;
        if (SliceStatus::Ok != args.file_path_map.read(err_bt, state.file,
                                                       &file_no)) [[unlikely]] {
            return Status::Fail;
        }

        Row const row = Row{
            .pc = state.address,
            .column_no = state.column,
            .line_no = state.line,
            .file_no = file_no,
        };
        if (ListPushStatus::Ok != args.rows->push(err_bt, row)) [[unlikely]] {
            return Status::Fail;
        }

        return Status::Ok;
    }

    inline static Status end_sequence_(Backtrace *_Nullable err_bt,
                                       RunArgs args, u64 pc_end) {
        if (args.rows == nullptr || args.sequences == nullptr ||
            args.sequence_ends == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        bool overflow = false;

        u64 const sequence_index = args.sequences->n_written();

        u32 const rows_end = u64_to_u32(args.rows->n_written(), &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u32 rows_start = 0;
        if (sequence_index > 0) {
            u64 const before_index = sub_unsafe_u64(sequence_index, 1);
            if (SliceStatus::Ok != args.sequence_ends->written().read(
                                       err_bt, before_index, &rows_start))
                [[unlikely]] {
                return Status::Fail;
            }
        }

        // ignore if empty
        if (rows_start == rows_end) {
            return Status::Ok;
        }

        if (rows_end <= rows_start) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        // row pc in this sequence should be non-decreasing
        {
            u64 prev_pc = 0;
            for (u64 i = rows_start; i < rows_end; i++) {
                Row row;
                if (SliceStatus::Ok !=
                    args.rows->written().read(err_bt, i, &row)) [[unlikely]] {
                    return Status::Fail;
                }

                if (prev_pc > row.pc) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }

                prev_pc = row.pc;
            }
        }

        Row begin_row;
        if (SliceStatus::Ok !=
            args.rows->written().read(err_bt, rows_start, &begin_row))
            [[unlikely]] {
            return Status::Fail;
        }

        u64 const last_row_index = sub_u64(rows_end, 1, &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        Row last_row;
        if (SliceStatus::Ok !=
            args.rows->written().read(err_bt, last_row_index, &last_row))
            [[unlikely]] {
            return Status::Fail;
        }

        u64 const pc_begin = begin_row.pc;
        u64 const min_pc_end = add_u64(last_row.pc, 1, &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }
        if (min_pc_end > pc_end) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        Sequence const sequence = Sequence{
            .pc_begin = pc_begin,
            .pc_end = pc_end,
        };
        if (ListPushStatus::Ok != args.sequences->push(err_bt, sequence))
            [[unlikely]] {
            return Status::Fail;
        }

        if (ListPushStatus::Ok != args.sequence_ends->push(err_bt, rows_end))
            [[unlikely]] {
            return Status::Fail;
        }

        return Status::Ok;
    }

    inline static Status run_instructions(Backtrace *_Nullable err_bt,
                                          RunArgs args) {
        if (args.input == nullptr || args.rows == nullptr ||
            args.sequences == nullptr || args.sequence_ends == nullptr)
            [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        RunState state = RunState::init();

        bool overflow = false;

        // We set this to false on start of every loop iteration and then
        // we set it to true only if the instruction was the end_sequence
        // instruction.
        //
        // Then we expect it to be true at exit because the last instruction is
        // defined to always be the end_sequence instruction by the DWARF
        // standard.
        bool end_sequence = true;

        while (args.input->offset() < args.expected_unit_end_offset) {
            end_sequence = false;

            u8 opcode = 0;
            if (Cursor::Status::Ok != args.input->read<u8>(err_bt, &opcode))
                [[unlikely]] {
                return Status::Fail;
            }

            switch (opcode) {
            case DW_LNS_copy: {
                if (Status::Ok != push_row_(err_bt, args, state)) [[unlikely]] {
                    return Status::Fail;
                }
                break;
            }
            case DW_LNS_advance_pc: {
                u64 operand = 0;
                if (Status::Ok != read_uleb128(err_bt, args.input, &operand))
                    [[unlikely]] {
                    return Status::Fail;
                }

                u64 const operation_advance = mul_u64(
                    args.minimum_instruction_length, operand, &overflow);
                state.address =
                    add_u64(state.address, operation_advance, &overflow);
                if (overflow) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                break;
            }
            case DW_LNS_advance_line: {
                i64 operand = 0;
                if (Status::Ok != read_sleb128(err_bt, args.input, &operand))
                    [[unlikely]] {
                    return Status::Fail;
                }
                i64 const l = add_i64(operand, state.line, &overflow);
                state.line = i64_to_u16(l, &overflow);
                if (overflow) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                break;
            }
            case DW_LNS_set_file: {
                u64 operand = 0;
                if (Status::Ok != read_uleb128(err_bt, args.input, &operand))
                    [[unlikely]] {
                    return Status::Fail;
                }

                state.file = u64_to_u16(operand, &overflow);
                if (overflow) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                break;
            }
            case DW_LNS_set_column: {
                u64 operand = 0;
                if (Status::Ok != read_uleb128(err_bt, args.input, &operand))
                    [[unlikely]] {
                    return Status::Fail;
                }

                state.column = u64_to_u16(operand, &overflow);
                if (overflow) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                break;
            }
            case DW_LNS_negate_stmt: {
                // no-op for us since we don't trace the is_stmt register.
                break;
            }
            case DW_LNS_set_basic_block: {
                // no-op for us
                break;
            }
            case DW_LNS_const_add_pc: {
                u8 const adjusted_opcode =
                    sub_u8(u8{255}, args.opcode_base, &overflow);
                u64 const operation_advance =
                    div_u8(adjusted_opcode, args.line_range, &overflow);
                u64 const advance = mul_u64(args.minimum_instruction_length,
                                            operation_advance, &overflow);
                state.address = add_u64(state.address, advance, &overflow);

                if (overflow) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                break;
            }
            case DW_LNS_fixed_advance_pc: {
                u16 param = 0;
                if (Cursor::Status::Ok != args.input->read<u16>(err_bt, &param))
                    [[unlikely]] {
                    return Status::Fail;
                }
                state.address = add_u64(state.address, param, &overflow);
                if (overflow) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                break;
            }
            case DW_LNS_set_prologue_end: {
                // no-op for us
                break;
            }
            case DW_LNS_set_epilogue_begin: {
                // no-op for us
                break;
            }
            case DW_LNS_set_isa: {
                // Unsupported. If we want to ignore this opcode we also need
                // to skip its leb128 operand so we don't misalign the input
                // stream.
                Backtrace::collect(err_bt);
                return Status::Fail;
            }
            case 0: {
                u64 len = 0;
                if (Status::Ok != read_uleb128(err_bt, args.input, &len))
                    [[unlikely]] {
                    return Status::Fail;
                }

                u64 const exit_offset =
                    add_u64(args.input->offset(), len, &overflow);
                if (overflow) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }

                u8 extended_opcode = 0;
                if (Cursor::Status::Ok !=
                    args.input->read<u8>(err_bt, &extended_opcode))
                    [[unlikely]] {
                    return Status::Fail;
                }

                switch (extended_opcode) {
                case DW_LNE_end_sequence: {
                    if (Status::Ok !=
                        end_sequence_(err_bt, args, state.address))
                        [[unlikely]] {
                        return Status::Fail;
                    }
                    state = RunState::init();
                    end_sequence = true;
                    break;
                }
                case DW_LNE_set_address: {
                    u64 new_addr = 0;
                    if (Cursor::Status::Ok !=
                        args.input->read<u64>(err_bt, &new_addr)) [[unlikely]] {
                        return Status::Fail;
                    }

                    state.address = new_addr;

                    break;
                }
                case DW_LNE_set_discriminator: {
                    u64 operand = 0;
                    if (Status::Ok != read_uleb128(err_bt, args.input,
                                                   &operand)) [[unlikely]] {
                        return Status::Fail;
                    }

                    (void)operand;
                    break;
                }
                case DW_LNE_reserved_: {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                default: {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                }

                if (args.input->offset() != exit_offset) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }
                // Not 100% sure about the check above, if that fails then
                // implement the check below (without panic) and comment the
                // above check.
                //
                // The check should probably fine as long as we don't
                // allow/ignore instructions that we don't know of by removing
                // the check in the default arm of the above switch statement.
                //
                // assert(Cursor::Status::Ok == args.input->seek(exit_offset));

                break;
            }
            default: {
                if (opcode < args.opcode_base) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }

                u8 const adjusted_opcode =
                    sub_u8(opcode, args.opcode_base, &overflow);

                u64 const operation_advance =
                    div_u8(adjusted_opcode, args.line_range, &overflow);

                u64 const advance = mul_u64(args.minimum_instruction_length,
                                            operation_advance, &overflow);

                state.address = add_u64(state.address, advance, &overflow);

                i32 const line_increment =
                    add_i32(args.line_base,
                            mod_u8(adjusted_opcode, args.line_range, &overflow),
                            &overflow);
                i32 const new_line =
                    add_i32(state.line, line_increment, &overflow);

                state.line = i32_to_u16(new_line, &overflow);

                if (overflow) [[unlikely]] {
                    Backtrace::collect(err_bt);
                    return Status::Fail;
                }

                if (Status::Ok != push_row_(err_bt, args, state)) [[unlikely]] {
                    return Status::Fail;
                }

                break;
            }
            }
        }

        if (!end_sequence) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        if (args.sequence_ends->n_written() != args.sequences->n_written())
            [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        return Status::Ok;
    }

    inline static Status parse_compilation_unit(Backtrace *_Nullable err_bt,
                                                Alloc *alloc, Alloc *tmp_alloc,
                                                Slice<u8> debug_line_str,
                                                Cursor *input, List<Row> *rows,
                                                List<Sequence> *sequences,
                                                List<u32> *sequence_ends,
                                                List<CString> *file_paths) {
        if (alloc == nullptr || tmp_alloc == nullptr || input == nullptr ||
            rows == nullptr || sequences == nullptr ||
            sequence_ends == nullptr || file_paths == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        if (alloc == tmp_alloc) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        bool overflow = false;

        u64 const tmp_alloc_initial_offset = tmp_alloc->offset();

        u32 unit_length = 0;
        if (Cursor::Status::Ok != input->read<u32>(err_bt, &unit_length))
            [[unlikely]] {
            return Status::Fail;
        }
        // this means DWARF 64bit version, we only support parsing the 32bit
        // version.
        if (unit_length == U32_MAX) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }
        u64 const expected_unit_end_offset =
            add_u64(input->offset(), unit_length, &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u16 version = 0;
        if (Cursor::Status::Ok != input->read<u16>(err_bt, &version))
            [[unlikely]] {
            return Status::Fail;
        }
        if (version != 5) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u8 address_size = 0;
        if (Cursor::Status::Ok != input->read<u8>(err_bt, &address_size))
            [[unlikely]] {
            return Status::Fail;
        }
        if (address_size != 8) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u8 segment_selector_size = 0;
        if (Cursor::Status::Ok !=
            input->read<u8>(err_bt, &segment_selector_size)) [[unlikely]] {
            return Status::Fail;
        }
        if (segment_selector_size != 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u32 header_length = 0;
        if (Cursor::Status::Ok != input->read<u32>(err_bt, &header_length))
            [[unlikely]] {
            return Status::Fail;
        }
        // We don't support 64bit dwarf format. Only 32bit is supported.
        if (header_length == U32_MAX) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u64 const expected_instructions_start_offset =
            add_u64(input->offset(), header_length, &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u8 minimum_instruction_length = 0;
        if (Cursor::Status::Ok !=
            input->read<u8>(err_bt, &minimum_instruction_length)) [[unlikely]] {
            return Status::Fail;
        }

        u8 maximum_operations_per_instruction = 0;
        if (Cursor::Status::Ok !=
            input->read<u8>(err_bt, &maximum_operations_per_instruction))
            [[unlikely]] {
            return Status::Fail;
        }
        // We are not on a VLIW architecture.
        if (maximum_operations_per_instruction != 1) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        // unused, we don't care about breakpoints since we are not implementing
        // a debugger.
        {
            u8 default_is_stmt = 0;
            if (Cursor::Status::Ok != input->read<u8>(err_bt, &default_is_stmt))
                [[unlikely]] {
                return Status::Fail;
            }
            (void)default_is_stmt;
        }

        i8 line_base = 0;
        if (Cursor::Status::Ok != input->read<i8>(err_bt, &line_base))
            [[unlikely]] {
            return Status::Fail;
        }

        u8 line_range = 0;
        if (Cursor::Status::Ok != input->read<u8>(err_bt, &line_range))
            [[unlikely]] {
            return Status::Fail;
        }
        if (line_range == 0) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u8 opcode_base = 0;
        if (Cursor::Status::Ok != input->read<u8>(err_bt, &opcode_base))
            [[unlikely]] {
            return Status::Fail;
        }

        // unused, we will error if we encounter an unknown opcode
        overflow = false;
        u8 const num_standard_opcodes = sub_u8(opcode_base, 1, &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        if (Cursor::Status::Ok !=
            input->skip(err_bt, num_standard_opcodes * sizeof(u8)))
            [[unlikely]] {
            return Status::Fail;
        }

        Slice<u16> file_path_map;
        if (Status::Ok != parse_filepaths(err_bt, alloc, tmp_alloc,
                                          debug_line_str, input, file_paths,
                                          &file_path_map)) [[unlikely]] {
            return Status::Fail;
        }

        // parsing file paths should have consumed the right number of bytes at
        // this point.
        if (input->offset() != expected_instructions_start_offset)
            [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        RunArgs const run_args = RunArgs{
            .input = input,
            .rows = rows,
            .sequences = sequences,
            .sequence_ends = sequence_ends,
            .file_path_map = file_path_map,
            .line_base = line_base,
            .line_range = line_range,
            .opcode_base = opcode_base,
            .minimum_instruction_length = minimum_instruction_length,
            .expected_unit_end_offset = expected_unit_end_offset,
        };
        if (Status::Ok != run_instructions(err_bt, run_args)) [[unlikely]] {
            return Status::Fail;
        }

        // we should have reached the unit end by now.
        if (input->offset() != expected_unit_end_offset) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        if (AllocResizeStatus::Ok !=
            tmp_alloc->resize(err_bt, tmp_alloc_initial_offset)) [[unlikely]] {
            return Status::Fail;
        }

        return Status::Ok;
    }

    template <typename T>
    inline static Status make_tmp_list_(Backtrace *_Nullable err_bt,
                                        Alloc *tmp_alloc, u64 len,
                                        List<T> *out) {
        if (tmp_alloc == nullptr || out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        SliceMut<T> mem;
        if (AllocStatus::Ok != tmp_alloc->alloc<T>(err_bt, len, &mem))
            [[unlikely]] {
            return Status::Fail;
        }
        *out = List<T>::init(mem);
        return Status::Ok;
    }

    inline static Status init(Backtrace *_Nullable err_bt, Alloc *alloc,
                              Alloc *tmp_alloc, Slice<u8> input_bytes,
                              Slice<u8> debug_line_str, DebugLine *out) {
        if (alloc == nullptr || tmp_alloc == nullptr || out == nullptr)
            [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        if (alloc == tmp_alloc) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        if (input_bytes.len() == 0) {
            *out = DebugLine{
                .file_paths = Slice<CString>::init_dangling(),
                .rows = Slice<Row>::init_dangling(),
                .sequences = Slice<Sequence>::init_dangling(),
                .sequence_ends = Slice<u32>::init_dangling(),
            };
            return Status::Ok;
        }

        u64 const tmp_alloc_initial_offset = tmp_alloc->offset();

        constexpr u64 max_num_files = 1024;
        List<CString> file_paths;
        if (Status::Ok != make_tmp_list_<CString>(err_bt, tmp_alloc,
                                                  max_num_files, &file_paths))
            [[unlikely]] {
            return Status::Fail;
        }

        constexpr u64 max_num_sequences = u64{1} << 16;
        List<Sequence> sequences;
        if (Status::Ok != make_tmp_list_<Sequence>(
                              err_bt, tmp_alloc, max_num_sequences, &sequences))
            [[unlikely]] {
            return Status::Fail;
        }

        List<u32> sequence_ends;
        if (Status::Ok != make_tmp_list_<u32>(err_bt, tmp_alloc,
                                              max_num_sequences,
                                              &sequence_ends)) [[unlikely]] {
            return Status::Fail;
        }

        constexpr u64 max_num_rows = u64{1} << 18;
        List<Row> rows;
        if (Status::Ok != make_tmp_list_<Row>(err_bt, tmp_alloc, max_num_rows,
                                              &rows)) [[unlikely]] {
            return Status::Fail;
        }

        Cursor input = Cursor::init(input_bytes);

        // iterate over compilation units
        while (!input.is_finished()) {
            if (Status::Ok != parse_compilation_unit(
                                  err_bt, alloc, tmp_alloc, debug_line_str,
                                  &input, &rows, &sequences, &sequence_ends,
                                  &file_paths)) [[unlikely]] {
                return Status::Fail;
            }
            if (sequences.n_written() != sequence_ends.n_written())
                [[unlikely]] {
                Backtrace::collect(err_bt);
                return Status::Fail;
            }
        }

        // ## move parsed data to regular alloc since we will discard the tmp
        // alloc.

        SliceMut<CString> file_paths_out;
        if (AllocStatus::Ok !=
            alloc->copy_from<CString>(err_bt, file_paths.written(),
                                      &file_paths_out)) [[unlikely]] {
            return Status::Fail;
        }

        SliceMut<Sequence> sequences_out;
        if (AllocStatus::Ok != alloc->copy_from<Sequence>(
                                   err_bt, sequences.written(), &sequences_out))
            [[unlikely]] {
            return Status::Fail;
        }

        SliceMut<u32> sequence_ends_out;
        if (AllocStatus::Ok !=
            alloc->copy_from<u32>(err_bt, sequence_ends.written(),
                                  &sequence_ends_out)) [[unlikely]] {
            return Status::Fail;
        }

        SliceMut<Row> rows_out;
        if (AllocStatus::Ok != alloc->copy_from<Row>(err_bt, rows.written(),
                                                     &rows_out)) [[unlikely]] {
            return Status::Fail;
        }

        // discard tmp memory
        if (AllocResizeStatus::Ok !=
            tmp_alloc->resize(err_bt, tmp_alloc_initial_offset)) [[unlikely]] {
            return Status::Fail;
        }

        *out = DebugLine{
            .file_paths = file_paths_out.as_const(),
            .rows = rows_out.as_const(),
            .sequences = sequences_out.as_const(),
            .sequence_ends = sequence_ends_out.as_const(),
        };
        return Status::Ok;
    }

    struct LineInfo {
        CString file_path;
        u16 line_no;
        u16 column_no;
    };

    enum class [[nodiscard]] GetLineInfosStatus : u8_c {
        Ok = 0,
        OutOfCapacity,
        Nullptr,
        NotFound,
    };

    inline LineInfo row_to_line_info_unsafe_(Row const row) const {
        return LineInfo{
            .file_path = this->file_paths.read_unsafe(row.file_no),
            .line_no = row.line_no,
            .column_no = row.column_no,
        };
    }

    inline GetLineInfosStatus get_line_infos(u64 pc,
                                             List<LineInfo> *out) const {
        if (out == nullptr) {
            return GetLineInfosStatus::Nullptr;
        }

        assert_dev(this->sequences.len() == this->sequence_ends.len());

        u64 sequence_index = 0;
        Sequence sq;
        bool found = false;
        for (u64 i = 0; i < this->sequences.len(); i++) {
            sq = this->sequences.read_unsafe(i);
            if (sq.pc_begin <= pc && sq.pc_end > pc) {
                sequence_index = i;
                found = true;
                break;
            }
        }

        if (!found) {
            return GetLineInfosStatus::NotFound;
        }

        u64 rows_begin = 0;
        if (sequence_index != 0) {
            rows_begin = this->sequence_ends.read_unsafe(sequence_index - 1);
        }
        u64 const rows_end = this->sequence_ends.read_unsafe(sequence_index);

        assert_dev(rows_end > rows_begin);

        assert_dev(this->rows.read_unsafe(rows_begin).pc <= pc);
        assert_dev(this->rows.read_unsafe(rows_begin).pc == sq.pc_begin);

        u64 row_idx = rows_begin;
        found = false;
        for (; row_idx < sub_unsafe_u64(rows_end, 1); row_idx++) {
            Row const next_row =
                this->rows.read_unsafe(add_unsafe_u64(row_idx, 1));
            if (pc < next_row.pc) {
                found = true;
                break;
            }
        }

        if (!found) {
            row_idx = sub_unsafe_u64(rows_end, 1);
        }

        u64 const row_pc = this->rows.read_unsafe(row_idx).pc;

        // Keep going backwards while row PC is same.
        // We do this to collect all source locations that correspond
        // to this PC.
        while (row_idx >= rows_begin) {
            Row const row = this->rows.read_unsafe(row_idx);

            if (row.pc != row_pc) {
                break;
            }

            if (out->is_full()) {
                return GetLineInfosStatus::OutOfCapacity;
            }

            assert_dev(ListPushStatus::Ok ==
                       out->push(nullptr, row_to_line_info_unsafe_(row)));

            if (row_idx == 0) {
                break;
            } else {
                row_idx--;
            }
        }

        return GetLineInfosStatus::Ok;
    }
};

} // namespace elf_debug_line

} // namespace zx

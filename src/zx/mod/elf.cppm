export module zx:elf;
import :backtrace;
import :def;
import :arith;
import :slice;
import :alloc;
import :checked_strlen;

export namespace zx {

namespace elf {

enum class [[nodiscard]] Status : u8_c {
    Ok = 0,
    Fail,
};

constexpr u32 SHT_NOBITS = 0x8__wbu;

// this is supposed to be equal to what might be commonly named Elf64_Shdr
extern "C" struct SectionHeader {
    u32 name;      /* Section name, index in string tbl */
    u32 type;      /* Type of section */
    u64 flags;     /* Miscellaneous section attributes */
    u64 addr;      /* Section virtual addr at execution */
    u64 offset;    /* Section file offset */
    u64 size;      /* Size of section in bytes */
    u32 link;      /* Index of another section */
    u32 info;      /* Additional section information */
    u64 addralign; /* Section alignment */
    u64 entsize;   /* Entry size if section holds table */
};

// size of the ELF "magic number" in bytes
constexpr u8 IDENT_SIZE = 16;

// this is supposed to be equal to what might be commonly named Elf64_Ehdr
extern "C" struct ElfHeader {
    u8 ident[IDENT_SIZE]; /* ELF "magic number" */
    u16 type;
    u16 machine;
    u32 version;
    u64 entry; /* Entry point virtual address */
    u64 phoff; /* Program header table file offset */
    u64 shoff; /* Section header table file offset */
    u32 flags;
    u16 ehsize;
    u16 phentsize;
    u16 phnum;
    u16 shentsize;
    u16 shnum;
    u16 shstrndx;
};

inline Status parse_section_name_table_(Backtrace *_Nullable err_bt,
                                        Slice<SectionHeader> headers,
                                        Slice<u8> data,
                                        SliceMut<Slice<u8>> out) {
    if (headers.len() != out.len()) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::Fail;
    }

    if (out.len() == 0) {
        return Status::Ok;
    }

    u8 starting_byte = 69;
    if (SliceStatus::Ok != data.read(err_bt, 0, &starting_byte)) [[unlikely]] {
        return Status::Fail;
    }
    if (starting_byte != 0) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::Fail;
    }

    // data starts with a null byte (we verified this right above), so there is
    // at least one null in it.
    u64 last_null_pos = 0;
    for (u64 i = 0; i < data.len(); i++) {
        if (data.read_unsafe(i) == 0) {
            last_null_pos = i;
        }
    }

    for (u64 i = 0; i < headers.len(); i++) {
        // this is supposed to be the index into `data` that the name of that
        // headers starts at.
        u64 const pos = headers.offset_unsafe(i)->name;

        // This guarantees that the name is null terminated. `last_null_pos`
        // is a valid index because data starts with a null byte.
        if (pos > last_null_pos) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u8 const *start = data.offset_unsafe(pos);
        u64 len = 0;
        if (CheckedStrlenStatus::Ok !=
            checked_strlen(err_bt, start, sub_unsafe_u64(data.len(), pos),
                           &len)) [[unlikely]] {
            return Status::Fail;
        }

        if (SliceStatus::Ok !=
            out.write(err_bt, i, Slice<u8>::init_unsafe(start, len)))
            [[unlikely]] {
            return Status::Fail;
        }
    }

    return Status::Ok;
}

struct Section {
    SectionHeader const *header;
    Slice<u8> body;
};

struct File {
    Slice<u8> m_buf;
    ElfHeader const *m_header;
    Slice<Slice<u8>> m_section_names;
    Slice<SectionHeader> m_section_headers;

    // Parses the buffer as an elf file.
    //
    // The resulting structure's lifetime is tied to `alloc` and `buf`.
    inline static Status init(Backtrace *_Nullable err_bt, Alloc *alloc,
                              Slice<u8> buf, File *out) {
        if (alloc == nullptr || out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        Slice<u8> header_bytes;
        if (SliceStatus::Ok != buf.slice(err_bt, 0, sizeof(ElfHeader),
                                         &header_bytes)) [[unlikely]] {
            return Status::Fail;
        }

        Slice<ElfHeader> header_list;
        if (SliceCastStatus::Ok !=
            header_bytes.cast<ElfHeader>(err_bt, &header_list)) [[unlikely]] {
            return Status::Fail;
        }
        if (header_list.len() != 1) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        ElfHeader const *header = nullptr;
        if (SliceStatus::Ok != header_list.offset(err_bt, 0, &header))
            [[unlikely]] {
            return Status::Fail;
        }

        if (header->ident[0] != 0x7f || header->ident[1] != 'E' ||
            header->ident[2] != 'L' || header->ident[3] != 'F') [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        if (header->ehsize != sizeof(ElfHeader)) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }
        if (header->shentsize != sizeof(SectionHeader)) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        bool overflow = false;
        u64 const section_headers_nbytes =
            mul_u64(sizeof(SectionHeader), header->shnum, &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        Slice<u8> section_header_bytes;
        if (SliceStatus::Ok != buf.slice(err_bt, header->shoff,
                                         section_headers_nbytes,
                                         &section_header_bytes)) [[unlikely]] {
            return Status::Fail;
        }

        Slice<SectionHeader> section_headers;
        if (SliceCastStatus::Ok != section_header_bytes.cast<SectionHeader>(
                                       err_bt, &section_headers)) [[unlikely]] {
            return Status::Fail;
        }
        if (section_headers.len() != header->shnum) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        Slice<u8> dummy;
        for (u64 i = 0; i < section_headers.len(); i++) {
            SectionHeader const *hdr = section_headers.offset_unsafe(i);

            if (hdr->type == SHT_NOBITS) {
                continue;
            }

            if (SliceStatus::Ok != buf.slice(err_bt, hdr->offset, hdr->size,
                                             &dummy)) [[unlikely]] {
                return Status::Fail;
            }
        }

        SectionHeader const *names_header = nullptr;
        if (SliceStatus::Ok !=
            section_headers.offset(err_bt, header->shstrndx, &names_header))
            [[unlikely]] {
            return Status::Fail;
        }

        SliceMut<Slice<u8>> section_names;
        if (AllocStatus::Ok !=
            alloc->alloc<Slice<u8>>(err_bt, header->shnum, &section_names))
            [[unlikely]] {
            return Status::Fail;
        }

        Slice<u8> section_names_data;
        if (SliceStatus::Ok != buf.slice(err_bt, names_header->offset,
                                         names_header->size,
                                         &section_names_data)) [[unlikely]] {
            return Status::Fail;
        }

        if (Status::Ok != parse_section_name_table_(
                              err_bt, section_headers, section_names_data,
                              section_names)) [[unlikely]] {
            return Status::Fail;
        }
        if (section_names.len() != section_headers.len()) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        *out = File{
            .m_buf = buf,
            .m_header = header,
            .m_section_names = section_names.as_const(),
            .m_section_headers = section_headers,
        };
        return Status::Ok;
    }

    inline Status get_section_index_(Backtrace *_Nullable err_bt,
                                     Slice<u8> name, u64 *out) const {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        Slice<Slice<u8>> section_names = this->m_section_names;

        for (u64 i = 0; i < section_names.len(); i++) {
            Slice<u8> nm = section_names.read_unsafe(i);

            if (nm.len() == name.len() && nm.memcmp_unsafe(name) == 0) {
                *out = i;
                return Status::Ok;
            }
        }

        Backtrace::collect(err_bt);
        return Status::Fail;
    }

    inline Status get_section(Backtrace *_Nullable err_bt, Slice<u8> name,
                              Section *out) const {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::Fail;
        }

        u64 index = 0;
        if (Status::Ok != this->get_section_index_(err_bt, name, &index))
            [[unlikely]] {
            return Status::Fail;
        }

        SectionHeader const *header = nullptr;
        if (SliceStatus::Ok != this->m_section_headers.offset(
                                   err_bt, index, &header)) [[unlikely]] {
            return Status::Fail;
        }

        if (header->type == SHT_NOBITS) {
            *out = Section{
                .header = header,
                .body = Slice<u8>::init_dangling(),
            };
            return Status::Ok;
        }

        Slice<u8> body;
        if (SliceStatus::Ok !=
            this->m_buf.slice(err_bt, header->offset, header->size, &body))
            [[unlikely]] {
            return Status::Fail;
        }

        *out = Section{
            .header = header,
            .body = body,
        };
        return Status::Ok;
    }
};

} // namespace elf

} // namespace zx

import zx;

using namespace zx;

static i8_c const *const ENVP[] = {
    "FOO=bar", "FOOBAR=baz", "ZX_TEST=123", "EMPTY=", "EQ=a=b", nullptr,
};

static i8_c const *const EMPTY_ENVP[] = {nullptr};

static Slice<u8> name_slice_(char const *name) {
    return CString::init_unsafe(name).as_slice();
}

static void test_found(Backtrace *err_bt, char const *name, char const *value) {
    CString out = CString::init_unsafe("");
    assert_with_trace(env::GetStatus::Ok == env::get_unsafe(err_bt, ENVP,
                                                            name_slice_(name),
                                                            &out),
                      err_bt);

    Slice<u8> const expected = name_slice_(value);
    assert(out.len() == expected.len());
    assert(out.as_slice().memcmp_unsafe(expected) == 0);
}

static void test_not_found(Backtrace *err_bt, char const *name) {
    CString out = CString::init_unsafe("");
    assert(env::GetStatus::NotFound ==
           env::get_unsafe(err_bt, ENVP, name_slice_(name), &out));
}

static void test_nullptr(Backtrace *err_bt) {
    CString out = CString::init_unsafe("");
    assert(env::GetStatus::Nullptr ==
           env::get_unsafe(err_bt, nullptr, name_slice_("FOO"), &out));

    assert(env::GetStatus::Nullptr ==
           env::get_unsafe(err_bt, ENVP, name_slice_("FOO"), nullptr));
}

static void test_empty_envp(Backtrace *err_bt) {
    CString out = CString::init_unsafe("");
    assert(env::GetStatus::NotFound ==
           env::get_unsafe(err_bt, EMPTY_ENVP, name_slice_("FOO"), &out));
}

int main(void) {
    Backtrace err_bt = Backtrace::init();

    test_found(&err_bt, "FOO", "bar");
    test_found(&err_bt, "FOOBAR", "baz");
    test_found(&err_bt, "ZX_TEST", "123");
    test_found(&err_bt, "EMPTY", "");
    test_found(&err_bt, "EQ", "a=b");

    test_not_found(&err_bt, "");
    test_not_found(&err_bt, "FO");
    test_not_found(&err_bt, "FOOB");
    test_not_found(&err_bt, "FOO=bar");
    test_not_found(&err_bt, "NOPE");

    test_nullptr(&err_bt);
    test_empty_envp(&err_bt);

    return 0;
}

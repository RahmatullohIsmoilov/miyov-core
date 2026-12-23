// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// The public ABI must not change under apps and plugins that are already
// built. Part 1 compares the headers with tests/abi_layout.inc at compile
// time (struct sizes, field offsets, enum values) and links every listed
// function. Part 2 calls the API the way an older and a newer app would.
//
// If part 1 fails after an addition to the API, run
// tools/gen_abi_baseline.py and check that its diff only adds.

#include "mv_test.hpp"

#include <miyov/miyov.h>
#include <miyov_abi.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

// ---- part 1: layout ------------------------------------------------------------

static_assert(sizeof(void *) == 8, "MiyovUI supports 64-bit targets only");

#define MV_ABI_STRUCT(type, size, align)                                                           \
    static_assert(sizeof(type) == (size), "size of " #type " changed");                            \
    static_assert(alignof(type) == (align), "alignment of " #type " changed");
#define MV_ABI_FIELD(type, field, offset, size)                                                    \
    static_assert(offsetof(type, field) == (offset), #type "." #field " moved");                   \
    static_assert(sizeof(type::field) == (size), "size of " #type "." #field " changed");
#define MV_ABI_VALUE(name, value) static_assert(static_cast<long long>(name) == (value), #name " changed");
#define MV_ABI_FUNCTION(name)
#include "abi_layout.inc"
#undef MV_ABI_STRUCT
#undef MV_ABI_FIELD
#undef MV_ABI_VALUE
#undef MV_ABI_FUNCTION

namespace {

using Function = void (*)();

// Every public function exists in the libraries this test links.
const Function kFunctions[] = {
#define MV_ABI_STRUCT(type, size, align)
#define MV_ABI_FIELD(type, field, offset, size)
#define MV_ABI_VALUE(name, value)
#define MV_ABI_FUNCTION(name) reinterpret_cast<Function>(&name),
#include "abi_layout.inc"
};

// ---- part 2: older and newer callers ---------------------------------------------

using miyov::abi::V01Size;

// The struct a newer header would have: today's plus a field.
template <typename T> struct Newer {
    T known;
    uint64_t added;
};

void test_read() {
    mv_window_desc in{};
    in.width = 640;
    mv_window_desc out{};
    out.width = 1;
    in.struct_size = 0;
    MV_CHECK(!miyov::abi::read(&in, out));
    in.struct_size = V01Size<mv_window_desc>::value - 1;
    MV_CHECK(!miyov::abi::read(&in, out));
    MV_CHECK_EQ(out.width, 1); // refused: untouched
    MV_CHECK(!miyov::abi::read(static_cast<const mv_window_desc *>(nullptr), out));

    in.struct_size = V01Size<mv_window_desc>::value;
    MV_CHECK(miyov::abi::read(&in, out));
    MV_CHECK_EQ(out.width, 640);
    MV_CHECK_EQ(out.struct_size, sizeof(mv_window_desc));

    Newer<mv_window_desc> newer{};
    newer.known.struct_size = sizeof(newer);
    newer.known.width = 800;
    newer.added = ~0ULL;
    MV_CHECK(miyov::abi::read(&newer.known, out));
    MV_CHECK_EQ(out.width, 800);
    MV_CHECK_EQ(out.struct_size, sizeof(mv_window_desc));
}

void test_write() {
    // write() never touches a byte past the caller's struct_size.
    alignas(mv_app_stats) unsigned char room[sizeof(mv_app_stats) + 16];
    const uint32_t size = V01Size<mv_app_stats>::value;
    std::memset(room, 0xA5, sizeof(room));
    std::memcpy(room, &size, sizeof(size));
    auto *old = reinterpret_cast<mv_app_stats *>(room);
    mv_app_stats value{};
    MV_CHECK(miyov::abi::write(old, value));
    MV_CHECK_EQ(old->struct_size, size);
    for (size_t i = size; i < sizeof(room); ++i) {
        MV_CHECK_EQ(room[i], 0xA5);
    }
    // Neither does the one call that initializes a struct.
    alignas(mv_layout_style) unsigned char style[sizeof(mv_layout_style) + 16];
    const uint32_t style_size = V01Size<mv_layout_style>::value;
    std::memset(style, 0xA5, sizeof(style));
    MV_CHECK_EQ(mv_layout_style_init(reinterpret_cast<mv_layout_style *>(style), style_size), MV_OK);
    for (size_t i = style_size; i < sizeof(style); ++i) {
        MV_CHECK_EQ(style[i], 0xA5);
    }
    MV_CHECK_EQ(mv_layout_style_init(reinterpret_cast<mv_layout_style *>(style), style_size - 1),
                MV_ERROR_INVALID_ARGUMENT);

    const uint32_t small = size - 1;
    std::memcpy(room, &small, sizeof(small));
    MV_CHECK(!miyov::abi::write(old, value));
}

// The API itself with a descriptor of `size` bytes.
mv_result create_app(uint32_t size) {
    Newer<mv_app_desc> desc{};
    desc.known.struct_size = size;
    desc.known.name = "abi";
    desc.added = ~0ULL;
    mv_app *app = nullptr;
    const mv_result result = mv_app_create(&desc.known, &app);
    MV_CHECK_EQ(app != nullptr, result == MV_OK);
    mv_app_destroy(app);
    return result;
}

void test_app() {
    MV_CHECK_EQ(create_app(sizeof(mv_app_desc)), MV_OK);
    MV_CHECK_EQ(create_app(V01Size<mv_app_desc>::value), MV_OK);
    MV_CHECK_EQ(create_app(sizeof(Newer<mv_app_desc>)), MV_OK);
    MV_CHECK_EQ(create_app(V01Size<mv_app_desc>::value - 1), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(create_app(0), MV_ERROR_INVALID_ARGUMENT);
}

// A plugin whose table is larger than this library knows: the size alone
// does not refuse it (abi_version decides).
void test_plugin_table() {
    Newer<mv_widget_class_vtable> table{};
    table.known.struct_size = sizeof(table);
    table.known.abi_version = MV_API_VERSION;
    table.known.class_name = "abi.Newer";
    table.known.create = [](void *, mv_widget *) -> void * { return nullptr; };
    table.known.destroy = [](void *) {};
    mv_widget_class_id id = 0;
    MV_CHECK_EQ(mv_register_widget_class(&table.known, &id), MV_OK);
    MV_CHECK_EQ(mv_unregister_widget_class(id), MV_OK);
}

// Arrays step by the caller's struct_size, not by this library's sizeof.
void test_array_stride() {
    mv_a11y_tree *tree = nullptr;
    MV_CHECK_EQ(mv_a11y_tree_create(&tree), MV_OK);
    mv_a11y_node *node = nullptr;
    MV_CHECK_EQ(mv_a11y_node_add_child(mv_a11y_tree_root(tree), MV_A11Y_ROLE_MULTILINE_TEXT_INPUT, &node), MV_OK);
    const uint8_t lengths[] = {1, 1, 1};
    Newer<mv_a11y_text_run> runs[2]{};
    for (Newer<mv_a11y_text_run> &r : runs) {
        r.known.struct_size = sizeof(r);
        r.known.text_utf8 = "abc";
        r.known.text_length = 3;
        r.known.char_lengths = lengths;
        r.known.char_count = 3;
        r.added = ~0ULL;
    }
    MV_CHECK_EQ(mv_a11y_node_set_text_runs(node, &runs[0].known, 2), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_get_text_run_count(node), 2U);
    // The second run was read from the right place: 3 characters, no more.
    MV_CHECK_EQ(mv_a11y_node_set_text_selection(node, mv_a11y_text_position{0, 0}, mv_a11y_text_position{1, 3}),
                MV_OK);
    MV_CHECK_EQ(mv_a11y_node_set_text_selection(node, mv_a11y_text_position{0, 0}, mv_a11y_text_position{1, 4}),
                MV_ERROR_INVALID_ARGUMENT);
    mv_a11y_tree_destroy(tree);
}

void test_versions() {
    constexpr uint32_t major = MV_API_VERSION_MAJOR_VALUE;
    constexpr uint32_t minor = MV_API_VERSION_MINOR_VALUE;
    MV_CHECK_EQ(mv_api_version(), MV_API_VERSION);
    MV_CHECK(mv_api_version_compatible(MV_API_VERSION));
    MV_CHECK(mv_api_version_compatible(MV_MAKE_VERSION(major, minor, 99))); // patches add nothing
    MV_CHECK(!mv_api_version_compatible(MV_MAKE_VERSION(major, minor + 1, 0)));
    MV_CHECK(!mv_api_version_compatible(MV_MAKE_VERSION(major + 1, 0, 0)));
    MV_CHECK(!mv_api_version_compatible(MV_MAKE_VERSION(0, 0, 9))); // before the ABI was stable
    MV_CHECK(!mv_api_version_compatible(0));
}

void test_functions() {
    for (const Function f : kFunctions) {
        MV_CHECK(f != nullptr);
    }
}

} // namespace

int main() {
    test_functions();
    test_read();
    test_write();
    test_app();
    test_plugin_table();
    test_array_stride();
    test_versions();
    MV_TEST_MAIN_END();
}

# A window in C++

The C interface is what Python uses too. It works from C11, C++ and every language
that can call C.

`CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.24)
project(hello CXX)
set(CMAKE_CXX_STANDARD 20)
add_subdirectory(miyov-core)
add_executable(hello main.cpp)
target_link_libraries(hello PRIVATE miyov-ui)
```

`main.cpp`:

```cpp
#include <miyov/miyov.h>

#include <cstdio>

static void clicked(mv_widget *, uint32_t, void *userdata) {
    static int count = 0;
    char text[64];
    std::snprintf(text, sizeof(text), "Clicked %d times", ++count);
    mv_widget_set_text(static_cast<mv_widget *>(userdata), text);
}

int main() {
    mv_app_desc app_desc{};
    app_desc.struct_size = sizeof(app_desc);
    app_desc.name = "Hello";
    mv_app *app = nullptr;
    if (mv_app_create(&app_desc, &app) != MV_OK) {
        return 1;
    }

    mv_ui_window_desc window_desc{};
    window_desc.struct_size = sizeof(window_desc);
    window_desc.title = "Hello";
    window_desc.width = 320;
    window_desc.height = 200;
    mv_ui_window *window = nullptr;
    if (mv_ui_window_create(app, &window_desc, &window) != MV_OK) {
        mv_app_destroy(app);
        return 1;
    }

    mv_widget *label = nullptr;
    mv_widget *button = nullptr;
    mv_widget_create(mv_ui_window_root(window), MV_WIDGET_LABEL, &label);
    mv_widget_set_text(label, "Hello");
    mv_widget_create(mv_ui_window_root(window), MV_WIDGET_BUTTON, &button);
    mv_widget_set_text(button, "Click me");
    mv_widget_connect(button, MV_WIDGET_EVENT_ACTIVATE, clicked, label, nullptr);

    const int code = mv_app_run(app);
    mv_app_destroy(app);
    return code;
}
```

Three rules run through the whole interface:

- **Functions return a `mv_result`.** `MV_OK` is 0, and nothing throws.
- **Structures begin with `struct_size`.** Set it, and a program built today works
  with later versions.
- **What you create, you destroy.** Destroying the app destroys its windows, and a
  window its widgets.

The examples in `examples/` show everything else, and the
[C reference](../reference/c.md) lists every function.

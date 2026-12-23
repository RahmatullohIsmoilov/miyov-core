# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# A separate project that uses an installed MiyovUI, as an app would: an app
# and a plugin it loads at run time. Run by the install.consumer test.
cmake_minimum_required(VERSION 3.21)
project(MiyovConsumer LANGUAGES C)

find_package(MiyovCore 0.1 CONFIG REQUIRED)

add_executable(consumer app.c)
target_link_libraries(consumer PRIVATE Miyov::ui ${CMAKE_DL_LIBS})

add_library(plugin MODULE plugin.c)
target_link_libraries(plugin PRIVATE Miyov::ui)
set_target_properties(plugin PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)

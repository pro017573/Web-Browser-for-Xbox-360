# Browser: real fetch (HTTP and HTTPS), litehtml layout, QuickJS-ng scripts, stb_image pictures, ImGui drawing.
cmake_minimum_required(VERSION 3.25)
project(xbrowser_phase3 C CXX)

set(IMGUI_DIR "$ENV{HOME}/imgui-xenon")
set(LH_DIR "$ENV{HOME}/litehtml")
set(LH_LIB "$ENV{HOME}/xbox-browser/litehtml_test/build/liblitehtml_xbox.a")
set(MBEDTLS_DIR "$ENV{HOME}/mbedtls-xenon")
set(STB_DIR "$ENV{HOME}/stb")
set(QJS_DIR "$ENV{HOME}/quickjs")

if(NOT EXISTS "${LH_LIB}")
        message(FATAL_ERROR "litehtml library not found at ${LH_LIB}. Build ~/xbox-browser/litehtml_test first.")
endif()
if(NOT EXISTS "${MBEDTLS_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "mbedtls-xenon not found at ${MBEDTLS_DIR}.")
endif()
if(NOT EXISTS "${STB_DIR}/stb_image.h")
        message(FATAL_ERROR "stb_image.h not found in ${STB_DIR}.")
endif()
if(NOT EXISTS "${QJS_DIR}/quickjs.c")
        message(FATAL_ERROR "quickjs.c not found in ${QJS_DIR}. Run: git clone --depth 1 https://github.com/quickjs-ng/quickjs.git ~/quickjs")
endif()

set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${MBEDTLS_DIR}" mbedtls)

add_library(imgui STATIC
        "${IMGUI_DIR}/imgui.cpp" "${IMGUI_DIR}/imgui_demo.cpp" "${IMGUI_DIR}/imgui_draw.cpp"
        "${IMGUI_DIR}/imgui_tables.cpp" "${IMGUI_DIR}/imgui_widgets.cpp")
target_include_directories(imgui PUBLIC "${IMGUI_DIR}" "${IMGUI_DIR}/backends")
target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
set_target_properties(imgui PROPERTIES CXX_STANDARD 17)

add_library(litehtml_xbox STATIC IMPORTED)
set_target_properties(litehtml_xbox PROPERTIES IMPORTED_LOCATION "${LH_LIB}")
target_include_directories(litehtml_xbox INTERFACE
        "${LH_DIR}/include" "${LH_DIR}/include/litehtml" "${LH_DIR}/src/gumbo/src")

# QuickJS-ng: only the engine itself, not its command-line tools, tests or OS module.
add_library(quickjs_xbox STATIC
        "${QJS_DIR}/quickjs.c" "${QJS_DIR}/libregexp.c" "${QJS_DIR}/libunicode.c" "${QJS_DIR}/dtoa.c")
set_target_properties(quickjs_xbox PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
target_include_directories(quickjs_xbox PUBLIC "${QJS_DIR}")
target_compile_definitions(quickjs_xbox PRIVATE _GNU_SOURCE "CONFIG_VERSION=\"xbox\"")
target_compile_options(quickjs_xbox PRIVATE -w)

add_executable(xbrowser main.cpp http.cpp imgdec.cpp js.cpp jsprelude.cpp media.cpp settings.cpp xbox_shims.c
        "${IMGUI_DIR}/backends/imgui_impl_xsdk.cpp")
set_target_properties(xbrowser PROPERTIES CXX_STANDARD 17)
target_compile_options(xbrowser PRIVATE -Wall)
target_link_libraries(xbrowser PRIVATE imgui litehtml_xbox quickjs_xbox mbedtls)
target_include_directories(xbrowser PRIVATE "${MBEDTLS_DIR}/include" "${STB_DIR}")
configure_file("${MBEDTLS_DIR}/programs/xsdk/cacert.pem" "${CMAKE_BINARY_DIR}/cacert.pem" COPYONLY)
set(FF_DIR "$ENV{HOME}/xbox-browser/ffmpeg-install")
target_include_directories(xbrowser PRIVATE "${FF_DIR}/include")
target_link_libraries(xbrowser PRIVATE
        "${FF_DIR}/lib/libavformat.a" "${FF_DIR}/lib/libavcodec.a"
        "${FF_DIR}/lib/libswscale.a" "${FF_DIR}/lib/libswresample.a"
        "${FF_DIR}/lib/libavutil.a" m)
xsdk_add_xex(xbrowser)
cmake_minimum_required(VERSION 3.20)
project(idcam_vcam LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(IDCAM_VCAM_TESTS "Bangun tes portabel untuk logika murni" OFF)
set(IDCAM_RUST_DEFAULT OFF)
if(MSVC)
    set(IDCAM_RUST_DEFAULT ON)
endif()
option(IDCAM_RUST_PIXELS "Use Rust camera processing and COM helpers" ${IDCAM_RUST_DEFAULT})

if(IDCAM_RUST_PIXELS)
    if(NOT MSVC)
        message(FATAL_ERROR "IDCAM_RUST_PIXELS requires MSVC")
    endif()
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(RUST_WINDOWS_TARGET "x86_64-pc-windows-msvc")
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(RUST_WINDOWS_TARGET "i686-pc-windows-msvc")
    else()
        message(FATAL_ERROR "Unsupported Windows architecture")
    endif()
    find_program(CARGO_EXECUTABLE cargo REQUIRED)
    get_filename_component(IDCAM_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
    set(RUST_TARGET_DIR "${CMAKE_BINARY_DIR}/rust-target")
    set(RUST_PIXELS_LIB "${RUST_TARGET_DIR}/${RUST_WINDOWS_TARGET}/release/idcam_native.lib")
    file(GLOB_RECURSE RUST_PIXEL_SOURCES CONFIGURE_DEPENDS
        "${IDCAM_ROOT}/rust/idcam-native/src/*.rs"
        "${IDCAM_ROOT}/rust/idcam-vcam/src/*.rs")
    set(IDCAM_RUSTFLAGS "-C target-feature=+crt-static")
    if(DEFINED ENV{USERPROFILE} AND NOT "$ENV{USERPROFILE}" STREQUAL "")
        string(APPEND IDCAM_RUSTFLAGS " --remap-path-prefix=$ENV{USERPROFILE}=/idcam/build")
    endif()
    add_custom_command(OUTPUT "${RUST_PIXELS_LIB}"
        COMMAND "${CMAKE_COMMAND}" -E env "RUSTFLAGS=${IDCAM_RUSTFLAGS}"
            "${CARGO_EXECUTABLE}" build --locked --release --target "${RUST_WINDOWS_TARGET}" -p idcam-native
            --target-dir "${RUST_TARGET_DIR}"
        WORKING_DIRECTORY "${IDCAM_ROOT}"
        DEPENDS ${RUST_PIXEL_SOURCES} "${IDCAM_ROOT}/Cargo.lock"
        VERBATIM)
    add_custom_target(idcam_rust_pixels_build DEPENDS "${RUST_PIXELS_LIB}")
    add_library(idcam_rust_pixels STATIC IMPORTED GLOBAL)
    set_target_properties(idcam_rust_pixels PROPERTIES IMPORTED_LOCATION "${RUST_PIXELS_LIB}")
    add_dependencies(idcam_rust_pixels idcam_rust_pixels_build)
endif()

# Tetapkan CRT sebelum target dibuat agar seluruh target MSVC memakai runtime
# yang sama. Mengubah variabel setelah add_library tidak mengubah target lama.
if(MSVC)
    # DLL dimuat ke proses host (OBS/peramban); hindari dependensi pada VC++ Runtime.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_library(idcam_frame_ops STATIC src/frame_ops.cpp)
target_include_directories(idcam_frame_ops PUBLIC src)
if(IDCAM_RUST_PIXELS)
    target_compile_definitions(idcam_frame_ops PUBLIC IDCAM_RUST_PIXELS)
    target_link_libraries(idcam_frame_ops PUBLIC idcam_rust_pixels ws2_32 userenv bcrypt ntdll dbghelp mfplat propsys runtimeobject)
endif()

# Lapisan murni backend Media Foundation (format, jam frame, konversi NV12); tanpa Windows API.
add_library(idcam_mf_core STATIC src/mf_convert.cpp)
target_include_directories(idcam_mf_core PUBLIC src)
target_link_libraries(idcam_mf_core PUBLIC idcam_frame_ops)
if(IDCAM_RUST_PIXELS)
    target_compile_definitions(idcam_mf_core PUBLIC IDCAM_RUST_PIXELS)
endif()

if(IDCAM_VCAM_TESTS)
    enable_testing()
    add_executable(native_tests tests/native_tests.cpp)
    target_link_libraries(native_tests PRIVATE idcam_frame_ops)
    find_package(Threads REQUIRED)
    target_link_libraries(native_tests PRIVATE Threads::Threads)
    add_test(NAME native_tests COMMAND native_tests)

    add_executable(mf_tests tests/mf_tests.cpp)
    target_link_libraries(mf_tests PRIVATE idcam_mf_core Threads::Threads)
    add_test(NAME mf_tests COMMAND mf_tests)
endif()

if(WIN32)
    if(IDCAM_RUST_PIXELS)
        set(DS_DLL_ENTRY src/rust_dll_bridge.cpp)
        set(MF_DLL_ENTRY src/rust_dll_bridge.cpp)
    else()
        set(DS_DLL_ENTRY src/dll_main.cpp)
        set(MF_DLL_ENTRY src/mf_dll.cpp)
    endif()
    add_library(idcam_vcam SHARED src/vcam_filter.cpp ${DS_DLL_ENTRY} src/slate.cpp idcam_vcam.def)
    target_link_libraries(idcam_vcam PRIVATE idcam_frame_ops strmiids ole32 oleaut32 uuid advapi32 user32 gdi32 winmm)
    target_compile_definitions(idcam_vcam PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    set_target_properties(idcam_vcam PROPERTIES OUTPUT_NAME idcam_vcam)
    if(MSVC)
        target_compile_options(idcam_vcam PRIVATE /W4 /permissive- /EHsc)
    endif()

    # Alat diagnosis mandiri (tanpa aplikasi IDCam): periksa DLL, pendaftaran COM, enumerasi DirectShow, filter, pin, tipe media, graph, dan frame.
    # Dibangun untuk x64 dan x86; setiap bitness menguji tampilan registri miliknya.
    add_executable(idcam_vcam_diag tools/vcam_diag.cpp)
    target_link_libraries(idcam_vcam_diag PRIVATE strmiids ole32 oleaut32 uuid advapi32 user32)
    target_compile_definitions(idcam_vcam_diag PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    set_target_properties(idcam_vcam_diag PROPERTIES OUTPUT_NAME idcam_vcam_diag)
    if(MSVC)
        target_compile_options(idcam_vcam_diag PRIVATE /W4 /permissive- /EHsc)
    endif()

    # Backend Media Foundation (Windows 11): sumber media yang dimuat Windows Frame Server. Hanya x64 (Frame Server adalah proses 64 bit).
    # Dibangun terpisah dari idcam_vcam.dll supaya backend DirectShow tidak tersentuh.
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        add_library(idcam_mfcam SHARED src/mf_source.cpp ${MF_DLL_ENTRY} src/slate.cpp idcam_mfcam.def)
        if(IDCAM_RUST_PIXELS)
            target_compile_definitions(idcam_mfcam PRIVATE IDCAM_MF_BACKEND)
        endif()
        target_link_libraries(idcam_mfcam PRIVATE idcam_mf_core mfplat mf mfuuid ole32 oleaut32 advapi32 user32 gdi32 propsys avrt)
        target_compile_definitions(idcam_mfcam PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
        set_target_properties(idcam_mfcam PROPERTIES OUTPUT_NAME idcam_mfcam)

        # Alat pasang/lepas/status kamera virtual MF dan selftest in-proc (tanpa Frame Server).
        add_executable(idcam_mfcam_ctl tools/mfcam_ctl.cpp tools/mfcam_selftest.cpp)
        target_link_libraries(idcam_mfcam_ctl PRIVATE idcam_mf_core mfplat mf mfreadwrite mfuuid ole32 oleaut32 advapi32 user32 propsys)
        target_compile_definitions(idcam_mfcam_ctl PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
        set_target_properties(idcam_mfcam_ctl PROPERTIES OUTPUT_NAME idcam_mfcam_ctl)
        if(MSVC)
            target_compile_options(idcam_mfcam PRIVATE /W4 /permissive- /EHsc)
            target_compile_options(idcam_mfcam_ctl PRIVATE /W4 /permissive- /EHsc)
        endif()
    endif()
endif()

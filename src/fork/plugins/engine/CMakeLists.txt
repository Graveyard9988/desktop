if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
        OR CMAKE_GENERATOR_PLATFORM MATCHES "[Aa][Rr][Mm]"
        OR CMAKE_CXX_COMPILER_ARCHITECTURE_ID MATCHES "[Aa][Rr][Mm]")
    return()
endif()

option(ENTINY_BUNDLE_PLUGINS "Bundle the Windows plugin engine" ON)
if(NOT ENTINY_BUNDLE_PLUGINS)
    return()
endif()

function(engine_source name url hash)
    set(file "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    file(DOWNLOAD "${url}" "${file}" EXPECTED_HASH "SHA256=${hash}" TLS_VERIFY ON)
    if(name MATCHES "\\.zip$")
        file(ARCHIVE_EXTRACT INPUT "${file}" DESTINATION "${file}.dir")
    endif()
endfunction()

engine_source(quickjs.zip
    https://github.com/quickjs-ng/quickjs/releases/download/v0.19.0/quickjs-amalgam.zip
    755a7a2f1c432402e31d7b7e903be09ce30d73a3be6ed4c9f219e1c0621946c7)
engine_source(quickjs-LICENSE.txt
    https://raw.githubusercontent.com/quickjs-ng/quickjs/v0.19.0/LICENSE
    96f73f9d2a16c21a36b418f06073be26e7d6d5e7c1bc99756b21a4f2c74ef171)
engine_source(python.zip
    https://www.python.org/ftp/python/3.13.17/python-3.13.17-embed-amd64.zip
    9e35319bffedab8b36ad44d8f377cb4f1733bcec257a0b6d04d94f01486ddb38)

set(qjs "${CMAKE_CURRENT_BINARY_DIR}/quickjs.zip.dir")
set(python "${CMAKE_CURRENT_BINARY_DIR}/python.zip.dir")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS inugram.js exteragram.py)
file(READ inugram.js inu)
file(READ exteragram.py extera)
configure_file(adapters.h.in adapters.h @ONLY)
add_library(entiny_engine SHARED engine.cpp "${qjs}/quickjs-amalgam.c")
target_include_directories(entiny_engine PRIVATE "${qjs}" "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(entiny_engine PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_features(entiny_engine PRIVATE c_std_11 cxx_std_20)
add_executable(entiny_plugin_worker worker.cpp)
target_compile_features(entiny_plugin_worker PRIVATE cxx_std_20)
target_link_libraries(entiny_plugin_worker PRIVATE entiny_engine advapi32)
target_compile_definitions(entiny_plugin_worker PRIVATE _WIN32_WINNT=0x0A00)
if(MSVC)
    # entiny: quickjs-amalgam.c needs stdatomic.h, which MSVC gates behind this flag; the VS
    # generator drops a COMPILE_LANGUAGE:C condition here, so it goes on the whole target instead
    target_compile_options(entiny_engine PRIVATE /utf-8 /bigobj /experimental:c11atomics)
    target_link_options(entiny_plugin_worker PRIVATE /STACK:8388608)
    set_target_properties(entiny_plugin_worker entiny_engine PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(dest "${CMAKE_CURRENT_BINARY_DIR}/bundle/$<CONFIG>")
set(files
    "$<TARGET_FILE:entiny_plugin_worker>"
    "$<TARGET_FILE:entiny_engine>"
    "${python}/python313.dll"
    "${python}/python313._pth"
    "${python}/python313.zip"
    "${python}/vcruntime140.dll"
    "${python}/vcruntime140_1.dll"
    "${python}/LICENSE.txt"
    "${CMAKE_CURRENT_BINARY_DIR}/quickjs-LICENSE.txt")
add_custom_command(OUTPUT "${dest}/entiny_bundle.h"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${dest}/plugin-engine"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${files} "${dest}/plugin-engine"
    COMMAND ${CMAKE_COMMAND} "-Ddest=${dest}" "-Dfiles=${files}" -P "${CMAKE_CURRENT_SOURCE_DIR}/manifest.cmake"
    DEPENDS ${files} manifest.cmake VERBATIM)
add_custom_target(entiny_plugin_bundle DEPENDS "${dest}/entiny_bundle.h")
add_dependencies(Telegram entiny_plugin_bundle)
target_include_directories(Telegram PRIVATE "${dest}")
target_compile_definitions(Telegram PRIVATE ENTINY_PLUGIN_BUNDLE)
target_link_libraries(Telegram PRIVATE userenv advapi32)
set(ENTINY_PLUGIN_DIR "${dest}/plugin-engine" PARENT_SCOPE)

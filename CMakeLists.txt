cmake_minimum_required(VERSION 3.21)
project(ViceMenu VERSION 0.38.0 LANGUAGES C CXX)

# the ViceHook release whose menu this port follows
set(VICEMENU_UPSTREAM "0.38.0")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "ViceMenu builds for x86-64 Linux only")
endif()

option(VICEMENU_TESTS "build the offline tests" ON)

# ---- ViceLua's lua host, settings and game side, which the menu shares -------------------------------------------
# its CMakeLists.txt finds the ViceHook for Linux sdk (VICEHOOK_SDK) and makes the vicehook and luahost targets
set(VICELUA_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../ViceLua" CACHE PATH "the ViceLua for Linux source folder")
if(NOT EXISTS "${VICELUA_SOURCE}/src/lua/host.h")
  message(FATAL_ERROR "no ViceLua for Linux source at ${VICELUA_SOURCE}: clone it there, or pass -DVICELUA_SOURCE=<dir>")
endif()
add_subdirectory(${VICELUA_SOURCE} vicelua EXCLUDE_FROM_ALL)

set(VM_WARNINGS -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  # a library whose inline statics are gnu unique objects can't be unloaded, and a plugin reload needs it gone
  set(VM_NO_UNIQUE -fno-gnu-unique)
endif()

# ---- lang/*.txt and mods/<id>/ as bytes for menu.cpp, made again when they change ---------------------------------
set(VM_GENERATED ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(GLOB VM_LANG_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/lang/*.txt)
set(VM_LANGS "// made by CMakeLists.txt from lang/*.txt, do not edit\n")
set(VM_LANG_LIST "")
set(VM_LANG_N 0)
foreach(f ${VM_LANG_FILES})
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${f})
  file(READ ${f} hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," hex "${hex}")
  string(APPEND VM_LANGS "static const unsigned char kLang${VM_LANG_N}[] = {${hex}0};\n")
  string(APPEND VM_LANG_LIST "reinterpret_cast<const char*>(kLang${VM_LANG_N}), ")
  math(EXPR VM_LANG_N "${VM_LANG_N} + 1")
endforeach()
string(APPEND VM_LANGS "static const char* const kShippedLangs[] = {${VM_LANG_LIST}nullptr};\n")
file(CONFIGURE OUTPUT ${VM_GENERATED}/vh_langs.h CONTENT "${VM_LANGS}")

# the lua mods built into the menu: a manifest.ini and a main.lua each
set(VM_BUILTINS "// made by CMakeLists.txt from mods/, do not edit\n")
set(VM_BUILTIN_LIST "")
foreach(id time)
  foreach(part manifest main)
    if(part STREQUAL "manifest")
      set(f ${CMAKE_CURRENT_SOURCE_DIR}/mods/${id}/manifest.ini)
    else()
      set(f ${CMAKE_CURRENT_SOURCE_DIR}/mods/${id}/main.lua)
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${f})
    file(READ ${f} hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," hex "${hex}")
    string(APPEND VM_BUILTINS "static const unsigned char kBuiltin_${id}_${part}[] = {${hex}0};\n")
  endforeach()
  string(APPEND VM_BUILTIN_LIST "{\"${id}\", reinterpret_cast<const char*>(kBuiltin_${id}_manifest), reinterpret_cast<const char*>(kBuiltin_${id}_main)}, ")
endforeach()
string(APPEND VM_BUILTINS "struct BuiltinMod { const char* id; const char* manifest; const char* main; };\n")
string(APPEND VM_BUILTINS "static const BuiltinMod kBuiltinMods[] = {${VM_BUILTIN_LIST}};\n")
file(CONFIGURE OUTPUT ${VM_GENERATED}/vh_builtins.h CONTENT "${VM_BUILTINS}")

# ---- what the plugin and the tests share: the zip reader's inflate ----------------------------------------------
add_library(vmsystem STATIC src/system/inflate.cpp)
target_compile_options(vmsystem PRIVATE ${VM_WARNINGS} ${VM_NO_UNIQUE})

# ---- the plugin: ViceMenu.so --------------------------------------------------------------------------------------
set(VM_EXPORTS ${CMAKE_CURRENT_SOURCE_DIR}/src/menu/exports.map)
add_library(ViceMenu SHARED src/menu/menu.cpp)
set_target_properties(ViceMenu PROPERTIES PREFIX "" OUTPUT_NAME ViceMenu)
target_include_directories(ViceMenu PRIVATE ${VM_GENERATED})
target_link_libraries(ViceMenu PRIVATE luahost vmsystem vicehook)
target_compile_options(ViceMenu PRIVATE ${VM_WARNINGS} ${VM_NO_UNIQUE})
target_link_options(ViceMenu PRIVATE -Wl,-z,defs -Wl,--version-script=${VM_EXPORTS})
set_property(TARGET ViceMenu APPEND PROPERTY LINK_DEPENDS ${VM_EXPORTS})
# no rpath: the loader finds libViceHook.so by its soname, among what the game has loaded already
set_target_properties(ViceMenu PROPERTIES SKIP_BUILD_RPATH ON)

# ---- tests -----------------------------------------------------------------------------------------------------
if(VICEMENU_TESTS)
  enable_testing()
  add_executable(test_model tests/model/settings.test.cpp)
  target_include_directories(test_model PRIVATE tests)
  target_link_libraries(test_model PRIVATE vmsystem luahost)
  target_compile_options(test_model PRIVATE ${VM_WARNINGS})
  add_test(NAME model COMMAND test_model WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

  # src/system/, a test each
  find_package(Threads REQUIRED)
  foreach(part folders keyboard process runstate sha256 workers)
    add_executable(test_system_${part} tests/system/${part}.test.cpp)
    target_include_directories(test_system_${part} PRIVATE tests)
    target_link_libraries(test_system_${part} PRIVATE vmsystem luahost Threads::Threads)
    target_compile_options(test_system_${part} PRIVATE ${VM_WARNINGS})
    add_test(NAME system.${part} COMMAND test_system_${part})
  endforeach()
endif()

# ---- the package: plugins/ for ViceHook's package folder ---------------------------------------------------------
install(TARGETS ViceMenu LIBRARY DESTINATION plugins)
install(DIRECTORY DESTINATION plugins/scripts)
# ViceHook loads only the .so files in plugins/: the rest of the package sits in a folder of its own beside them
install(FILES LICENSE NOTICE.md README.md DESTINATION plugins/ViceMenu)
install(DIRECTORY docs DESTINATION plugins/ViceMenu)

cmake_minimum_required(VERSION 3.16)
project(sugar_rt C)
set(CMAKE_C_STANDARD 99)

set(LUA_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/lua-5.2.4/src)
file(GLOB LUA_SRC ${LUA_DIR}/*.c)
list(REMOVE_ITEM LUA_SRC ${LUA_DIR}/lua.c ${LUA_DIR}/luac.c)
add_library(lua52 STATIC ${LUA_SRC} ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/LuaBitOp-1.0.3/bit.c)
target_include_directories(lua52 PUBLIC ${LUA_DIR})
target_compile_definitions(lua52 PUBLIC LUA_COMPAT_ALL)
if(NOT PSP)
  target_compile_definitions(lua52 PUBLIC LUA_USE_POSIX)
endif()

file(GLOB RT_SRC ${CMAKE_CURRENT_SOURCE_DIR}/src/*.c)
add_executable(sugar ${RT_SRC})
find_package(ZLIB REQUIRED)
find_package(PNG REQUIRED)
target_link_libraries(sugar lua52 PNG::PNG ZLIB::ZLIB m)
target_compile_options(sugar PRIVATE -Wall -Wextra -Wno-unused-parameter)

# plain interpreter with our Lua patches, for tests
add_executable(lua52i ${LUA_DIR}/lua.c)
target_link_libraries(lua52i lua52 m)

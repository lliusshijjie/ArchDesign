cmake_minimum_required(VERSION 3.20)
project(muduo_accept_and_io_loops CXX)

# 先用上游 CMake 构建 muduo_net，再把两个路径传进来（见 README 的运行命令）。
set(MUDUO_SRC "" CACHE PATH "muduo v2.0.2 源码目录")
set(MUDUO_BUILD "" CACHE PATH "上游构建目录（含 lib/libmuduo_net.a）")
if(NOT MUDUO_SRC OR NOT MUDUO_BUILD)
    message(FATAL_ERROR "需要 -DMUDUO_SRC=... -DMUDUO_BUILD=...")
endif()

find_package(Threads REQUIRED)
add_executable(accept_lab main.cpp recorder.cpp lab_server.cpp client.cpp scenarios.cpp)
target_compile_features(accept_lab PRIVATE cxx_std_20)
target_include_directories(accept_lab PRIVATE ${MUDUO_SRC})
target_link_libraries(accept_lab PRIVATE
    ${MUDUO_BUILD}/lib/libmuduo_net.a ${MUDUO_BUILD}/lib/libmuduo_base.a Threads::Threads)

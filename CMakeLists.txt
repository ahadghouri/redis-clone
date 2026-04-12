cmake_minimum_required(VERSION 4.1)
project(redis)

set(CMAKE_CXX_STANDARD 20)

add_executable(server server.cpp hashtable.h)

add_executable(client client.cpp
        hashtable.h)

add_executable(hashtable hashtable.cpp)
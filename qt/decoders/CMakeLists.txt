cmake_minimum_required(VERSION 3.19)
project(logic_decoders LANGUAGES CXX)
add_library(logic_decoders
    decoder.cpp
    include/logic/decoder.h
)
target_include_directories(logic_decoders PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(logic_decoders PUBLIC cxx_std_17)

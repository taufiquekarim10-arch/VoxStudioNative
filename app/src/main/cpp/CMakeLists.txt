cmake_minimum_required(VERSION 3.22.1)
project(voxstudio LANGUAGES CXX)

add_library(voxstudio SHARED native-lib.cpp)

target_compile_features(voxstudio PRIVATE cxx_std_17)

find_package(oboe REQUIRED CONFIG)

target_link_libraries(voxstudio
    oboe::oboe
    log
)

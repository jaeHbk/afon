cmake_minimum_required(VERSION 3.20)

project(afon_package_consumer LANGUAGES CXX)

find_package(afon CONFIG REQUIRED)

add_executable(afon_package_consumer main.cpp)
target_link_libraries(
  afon_package_consumer
  PRIVATE afon::afon
)

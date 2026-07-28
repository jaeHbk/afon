cmake_minimum_required(VERSION 3.20)

project(taskstead_package_consumer LANGUAGES CXX)

find_package(taskstead CONFIG REQUIRED)

add_executable(taskstead_package_consumer main.cpp)
target_link_libraries(
  taskstead_package_consumer
  PRIVATE taskstead::taskstead
)

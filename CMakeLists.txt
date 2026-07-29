cmake_minimum_required(VERSION 3.20)

project(
  taskstead
  VERSION 0.1.0
  DESCRIPTION "A bounded structured task runtime for C++20"
  LANGUAGES CXX
)

include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

find_package(Threads REQUIRED)

option(TASKSTEAD_BUILD_TESTS "Build Taskstead unit tests" ${PROJECT_IS_TOP_LEVEL})
option(TASKSTEAD_BUILD_EXAMPLES "Build Taskstead examples" ${PROJECT_IS_TOP_LEVEL})
option(TASKSTEAD_BUILD_BENCHMARKS "Build Taskstead benchmarks" OFF)
option(
  TASKSTEAD_BUILD_APPLICATIONS
  "Build Taskstead reference applications"
  ${PROJECT_IS_TOP_LEVEL}
)

add_library(taskstead src/runtime.cpp)
add_library(taskstead::taskstead ALIAS taskstead)

target_compile_features(taskstead PUBLIC cxx_std_20)
set_target_properties(
  taskstead
  PROPERTIES
    CXX_EXTENSIONS OFF
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)

target_include_directories(
  taskstead
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(taskstead PUBLIC Threads::Threads)

if(MSVC)
  target_compile_options(taskstead PRIVATE /W4 /permissive-)
else()
  target_compile_options(taskstead PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(TASKSTEAD_BUILD_TESTS)
  enable_testing()
  add_executable(taskstead_tests tests/runtime_test.cpp)
  target_link_libraries(taskstead_tests PRIVATE taskstead::taskstead)
  set_target_properties(taskstead_tests PROPERTIES CXX_EXTENSIONS OFF)
  add_test(NAME taskstead_tests COMMAND taskstead_tests)
endif()

if(TASKSTEAD_BUILD_EXAMPLES)
  add_executable(taskstead_pipeline_example examples/pipeline.cpp)
  target_link_libraries(taskstead_pipeline_example PRIVATE taskstead::taskstead)
  set_target_properties(taskstead_pipeline_example PROPERTIES CXX_EXTENSIONS OFF)
endif()

if(TASKSTEAD_BUILD_BENCHMARKS)
  add_executable(taskstead_throughput_benchmark benchmarks/throughput.cpp)
  target_link_libraries(
    taskstead_throughput_benchmark
    PRIVATE taskstead::taskstead
  )
  set_target_properties(
    taskstead_throughput_benchmark
    PROPERTIES CXX_EXTENSIONS OFF
  )

  if(MSVC)
    target_compile_options(
      taskstead_throughput_benchmark
      PRIVATE /W4 /permissive-
    )
  else()
    target_compile_options(
      taskstead_throughput_benchmark
      PRIVATE -Wall -Wextra -Wpedantic
    )
  endif()

  if(TASKSTEAD_BUILD_TESTS)
    add_test(
      NAME taskstead_benchmark_smoke
      COMMAND taskstead_throughput_benchmark --tasks 8 --iterations 1
    )
  endif()
endif()

if(TASKSTEAD_BUILD_APPLICATIONS)
  add_subdirectory(apps/dupes)
  add_subdirectory(apps/logs)
endif()

configure_package_config_file(
  cmake/tasksteadConfig.cmake.in
  "${CMAKE_CURRENT_BINARY_DIR}/tasksteadConfig.cmake"
  INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/taskstead"
)

write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/tasksteadConfigVersion.cmake"
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion
)

install(
  TARGETS taskstead
  EXPORT tasksteadTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
  INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)

install(
  DIRECTORY include/
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)

install(
  EXPORT tasksteadTargets
  FILE tasksteadTargets.cmake
  NAMESPACE taskstead::
  DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/taskstead"
)

install(
  FILES
    "${CMAKE_CURRENT_BINARY_DIR}/tasksteadConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/tasksteadConfigVersion.cmake"
  DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/taskstead"
)

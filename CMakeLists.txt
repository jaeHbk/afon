cmake_minimum_required(VERSION 3.20)

project(
  afon
  VERSION 0.1.0
  DESCRIPTION "A bounded structured task runtime for C++20"
  LANGUAGES CXX
)

include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

find_package(Threads REQUIRED)

option(AFON_BUILD_TESTS "Build Afon unit tests" ${PROJECT_IS_TOP_LEVEL})
option(AFON_BUILD_EXAMPLES "Build Afon examples" ${PROJECT_IS_TOP_LEVEL})
option(AFON_BUILD_BENCHMARKS "Build Afon benchmarks" OFF)
option(
  AFON_BUILD_APPLICATIONS
  "Build Afon reference applications"
  ${PROJECT_IS_TOP_LEVEL}
)

add_library(afon src/runtime.cpp)
add_library(afon::afon ALIAS afon)

target_compile_features(afon PUBLIC cxx_std_20)
set_target_properties(
  afon
  PROPERTIES
    CXX_EXTENSIONS OFF
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)

target_include_directories(
  afon
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(afon PUBLIC Threads::Threads)

if(MSVC)
  target_compile_options(afon PRIVATE /W4 /permissive-)
else()
  target_compile_options(afon PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(AFON_BUILD_TESTS)
  enable_testing()
  add_executable(afon_tests tests/runtime_test.cpp)
  target_link_libraries(afon_tests PRIVATE afon::afon)
  set_target_properties(afon_tests PROPERTIES CXX_EXTENSIONS OFF)
  add_test(NAME afon_tests COMMAND afon_tests)
endif()

if(AFON_BUILD_EXAMPLES)
  add_executable(afon_pipeline_example examples/pipeline.cpp)
  target_link_libraries(afon_pipeline_example PRIVATE afon::afon)
  set_target_properties(afon_pipeline_example PROPERTIES CXX_EXTENSIONS OFF)
endif()

if(AFON_BUILD_BENCHMARKS)
  add_executable(afon_throughput_benchmark benchmarks/throughput.cpp)
  target_link_libraries(
    afon_throughput_benchmark
    PRIVATE afon::afon
  )
  set_target_properties(
    afon_throughput_benchmark
    PROPERTIES CXX_EXTENSIONS OFF
  )

  if(MSVC)
    target_compile_options(
      afon_throughput_benchmark
      PRIVATE /W4 /permissive-
    )
  else()
    target_compile_options(
      afon_throughput_benchmark
      PRIVATE -Wall -Wextra -Wpedantic
    )
  endif()

  if(AFON_BUILD_TESTS)
    add_test(
      NAME afon_benchmark_smoke
      COMMAND afon_throughput_benchmark --tasks 8 --iterations 1
    )
  endif()
endif()

if(AFON_BUILD_APPLICATIONS)
  add_subdirectory(apps/dupes)
  add_subdirectory(apps/logs)
  add_subdirectory(apps/manifest)
endif()

if(AFON_BUILD_BENCHMARKS AND AFON_BUILD_APPLICATIONS)
  add_executable(afon_application_benchmark benchmarks/applications.cpp)
  target_link_libraries(
    afon_application_benchmark
    PRIVATE
      afon_dupes_support
      afon_logs_support
  )
  set_target_properties(
    afon_application_benchmark
    PROPERTIES CXX_EXTENSIONS OFF
  )

  if(MSVC)
    target_compile_options(
      afon_application_benchmark
      PRIVATE /W4 /permissive-
    )
  else()
    target_compile_options(
      afon_application_benchmark
      PRIVATE -Wall -Wextra -Wpedantic
    )
  endif()

  if(AFON_BUILD_TESTS)
    add_test(
      NAME afon_application_benchmark_smoke
      COMMAND
        afon_application_benchmark
        --files 8
        --small-bytes 64
        --large-bytes 512
        --iterations 1
        --workers 1
        --queue-capacities 2
    )
  endif()
endif()

configure_package_config_file(
  cmake/afonConfig.cmake.in
  "${CMAKE_CURRENT_BINARY_DIR}/afonConfig.cmake"
  INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/afon"
)

write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/afonConfigVersion.cmake"
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion
)

install(
  TARGETS afon
  EXPORT afonTargets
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
  EXPORT afonTargets
  FILE afonTargets.cmake
  NAMESPACE afon::
  DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/afon"
)

install(
  FILES
    "${CMAKE_CURRENT_BINARY_DIR}/afonConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/afonConfigVersion.cmake"
  DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/afon"
)

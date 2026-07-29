add_library(
  taskstead_dupes_support
  STATIC
  src/cli.cpp
  src/finder.cpp
)

target_compile_features(taskstead_dupes_support PUBLIC cxx_std_20)
target_include_directories(
  taskstead_dupes_support
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(taskstead_dupes_support PUBLIC taskstead::taskstead)
set_target_properties(taskstead_dupes_support PROPERTIES CXX_EXTENSIONS OFF)

add_executable(taskstead_dupes_cli src/main.cpp)
target_link_libraries(taskstead_dupes_cli PRIVATE taskstead_dupes_support)
set_target_properties(
  taskstead_dupes_cli
  PROPERTIES
    CXX_EXTENSIONS OFF
    OUTPUT_NAME taskstead-dupes
)

if(MSVC)
  target_compile_options(taskstead_dupes_support PRIVATE /W4 /permissive-)
  target_compile_options(taskstead_dupes_cli PRIVATE /W4 /permissive-)
else()
  target_compile_options(
    taskstead_dupes_support
    PRIVATE -Wall -Wextra -Wpedantic
  )
  target_compile_options(taskstead_dupes_cli PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(TASKSTEAD_BUILD_TESTS)
  add_executable(taskstead_dupes_tests tests/dupes_test.cpp)
  target_link_libraries(taskstead_dupes_tests PRIVATE taskstead_dupes_support)
  set_target_properties(taskstead_dupes_tests PROPERTIES CXX_EXTENSIONS OFF)

  if(MSVC)
    target_compile_options(taskstead_dupes_tests PRIVATE /W4 /permissive-)
  else()
    target_compile_options(
      taskstead_dupes_tests
      PRIVATE -Wall -Wextra -Wpedantic
    )
  endif()

  add_test(NAME taskstead_dupes_tests COMMAND taskstead_dupes_tests)
endif()

install(TARGETS taskstead_dupes_cli RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

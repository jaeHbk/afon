add_library(
  taskstead_logs_support
  STATIC
  src/analyzer.cpp
  src/cli.cpp
)

target_compile_features(taskstead_logs_support PUBLIC cxx_std_20)
target_include_directories(
  taskstead_logs_support
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(taskstead_logs_support PUBLIC taskstead::taskstead)
set_target_properties(taskstead_logs_support PROPERTIES CXX_EXTENSIONS OFF)

add_executable(taskstead_logs_cli src/main.cpp)
target_link_libraries(taskstead_logs_cli PRIVATE taskstead_logs_support)
set_target_properties(
  taskstead_logs_cli
  PROPERTIES
    CXX_EXTENSIONS OFF
    OUTPUT_NAME taskstead-logs
)

if(MSVC)
  target_compile_options(taskstead_logs_support PRIVATE /W4 /permissive-)
  target_compile_options(taskstead_logs_cli PRIVATE /W4 /permissive-)
else()
  target_compile_options(
    taskstead_logs_support
    PRIVATE -Wall -Wextra -Wpedantic
  )
  target_compile_options(taskstead_logs_cli PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(TASKSTEAD_BUILD_TESTS)
  add_executable(taskstead_logs_tests tests/logs_test.cpp)
  target_link_libraries(taskstead_logs_tests PRIVATE taskstead_logs_support)
  set_target_properties(taskstead_logs_tests PROPERTIES CXX_EXTENSIONS OFF)

  if(MSVC)
    target_compile_options(taskstead_logs_tests PRIVATE /W4 /permissive-)
  else()
    target_compile_options(
      taskstead_logs_tests
      PRIVATE -Wall -Wextra -Wpedantic
    )
  endif()

  add_test(NAME taskstead_logs_tests COMMAND taskstead_logs_tests)
endif()

install(TARGETS taskstead_logs_cli RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

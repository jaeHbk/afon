add_library(
  afon_logs_support
  STATIC
  src/analyzer.cpp
  src/cli.cpp
)

target_compile_features(afon_logs_support PUBLIC cxx_std_20)
target_include_directories(
  afon_logs_support
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(afon_logs_support PUBLIC afon::afon)
set_target_properties(afon_logs_support PROPERTIES CXX_EXTENSIONS OFF)

add_executable(afon_logs_cli src/main.cpp)
target_link_libraries(afon_logs_cli PRIVATE afon_logs_support)
set_target_properties(
  afon_logs_cli
  PROPERTIES
    CXX_EXTENSIONS OFF
    OUTPUT_NAME afon-logs
)

if(MSVC)
  target_compile_options(afon_logs_support PRIVATE /W4 /permissive-)
  target_compile_options(afon_logs_cli PRIVATE /W4 /permissive-)
else()
  target_compile_options(
    afon_logs_support
    PRIVATE -Wall -Wextra -Wpedantic
  )
  target_compile_options(afon_logs_cli PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(AFON_BUILD_TESTS)
  add_executable(afon_logs_tests tests/logs_test.cpp)
  target_link_libraries(afon_logs_tests PRIVATE afon_logs_support)
  set_target_properties(afon_logs_tests PROPERTIES CXX_EXTENSIONS OFF)

  if(MSVC)
    target_compile_options(afon_logs_tests PRIVATE /W4 /permissive-)
  else()
    target_compile_options(
      afon_logs_tests
      PRIVATE -Wall -Wextra -Wpedantic
    )
  endif()

  add_test(NAME afon_logs_tests COMMAND afon_logs_tests)
endif()

install(TARGETS afon_logs_cli RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

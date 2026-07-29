add_library(
  afon_dupes_support
  STATIC
  src/cli.cpp
  src/finder.cpp
)

target_compile_features(afon_dupes_support PUBLIC cxx_std_20)
target_include_directories(
  afon_dupes_support
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(afon_dupes_support PUBLIC afon::afon)
set_target_properties(afon_dupes_support PROPERTIES CXX_EXTENSIONS OFF)

add_executable(afon_dupes_cli src/main.cpp)
target_link_libraries(afon_dupes_cli PRIVATE afon_dupes_support)
set_target_properties(
  afon_dupes_cli
  PROPERTIES
    CXX_EXTENSIONS OFF
    OUTPUT_NAME afon-dupes
)

if(MSVC)
  target_compile_options(afon_dupes_support PRIVATE /W4 /permissive-)
  target_compile_options(afon_dupes_cli PRIVATE /W4 /permissive-)
else()
  target_compile_options(
    afon_dupes_support
    PRIVATE -Wall -Wextra -Wpedantic
  )
  target_compile_options(afon_dupes_cli PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(AFON_BUILD_TESTS)
  add_executable(afon_dupes_tests tests/dupes_test.cpp)
  target_link_libraries(afon_dupes_tests PRIVATE afon_dupes_support)
  set_target_properties(afon_dupes_tests PROPERTIES CXX_EXTENSIONS OFF)

  if(MSVC)
    target_compile_options(afon_dupes_tests PRIVATE /W4 /permissive-)
  else()
    target_compile_options(
      afon_dupes_tests
      PRIVATE -Wall -Wextra -Wpedantic
    )
  endif()

  add_test(NAME afon_dupes_tests COMMAND afon_dupes_tests)
endif()

install(TARGETS afon_dupes_cli RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

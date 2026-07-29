add_library(
  afon_manifest_support
  STATIC
  src/cli.cpp
  src/manifest.cpp
  src/sha256.cpp
)

target_compile_features(afon_manifest_support PUBLIC cxx_std_20)
target_include_directories(
  afon_manifest_support
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(afon_manifest_support PUBLIC afon::afon)
set_target_properties(afon_manifest_support PROPERTIES CXX_EXTENSIONS OFF)

add_executable(afon_manifest_cli src/main.cpp)
target_link_libraries(afon_manifest_cli PRIVATE afon_manifest_support)
set_target_properties(
  afon_manifest_cli
  PROPERTIES
    CXX_EXTENSIONS OFF
    OUTPUT_NAME afon-manifest
)

if(MSVC)
  target_compile_options(afon_manifest_support PRIVATE /W4 /permissive-)
  target_compile_options(afon_manifest_cli PRIVATE /W4 /permissive-)
else()
  target_compile_options(
    afon_manifest_support
    PRIVATE -Wall -Wextra -Wpedantic
  )
  target_compile_options(afon_manifest_cli PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(AFON_BUILD_TESTS)
  add_executable(afon_manifest_tests tests/manifest_test.cpp)
  target_link_libraries(afon_manifest_tests PRIVATE afon_manifest_support)
  set_target_properties(afon_manifest_tests PROPERTIES CXX_EXTENSIONS OFF)

  if(MSVC)
    target_compile_options(afon_manifest_tests PRIVATE /W4 /permissive-)
  else()
    target_compile_options(
      afon_manifest_tests
      PRIVATE -Wall -Wextra -Wpedantic
    )
  endif()

  add_test(NAME afon_manifest_tests COMMAND afon_manifest_tests)
endif()

install(TARGETS afon_manifest_cli RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

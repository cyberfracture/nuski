list(APPEND NUSKI_GFX_SOURCES
  src/gfx/draw_list.cpp
  src/gfx/painter.cpp
  src/gfx/atlas.cpp
  src/gfx/png.cpp
  src/gfx/tiny_svg.cpp
  src/gfx/software_backend.cpp)

if(MSVC)
  set_property(SOURCE src/gfx/software_backend.cpp APPEND PROPERTY COMPILE_OPTIONS /fp:strict)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  set_property(SOURCE src/gfx/software_backend.cpp APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=off)
endif()

list(APPEND NUSKI_GFX_SOURCES
  src/gfx/draw_list.cpp
  src/gfx/painter.cpp
  src/gfx/atlas.cpp
  src/gfx/png.cpp
  src/gfx/jpeg.cpp
  src/gfx/gif.cpp
  src/gfx/bmp_ico.cpp
  src/gfx/document_image_cache.cpp
  src/gfx/tiny_svg.cpp
  src/gfx/damage_plan.cpp
  src/gfx/software_spans_avx2.cpp
  src/gfx/software_backend.cpp)

if(MSVC)
  set_property(SOURCE src/gfx/software_backend.cpp APPEND PROPERTY COMPILE_OPTIONS /fp:strict)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  set_property(SOURCE src/gfx/software_backend.cpp APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=off)
endif()

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
  if(MSVC)
    set_property(SOURCE src/gfx/software_spans_avx2.cpp APPEND PROPERTY COMPILE_OPTIONS /arch:AVX2 /fp:strict)
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_property(SOURCE src/gfx/software_spans_avx2.cpp APPEND PROPERTY COMPILE_OPTIONS -mavx2 -mno-fma -ffp-contract=off)
  endif()
endif()

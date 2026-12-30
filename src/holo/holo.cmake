# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
list(APPEND NUSKI_HOLO_SOURCES
  src/holo/holo_simd_scalar.cpp
  src/holo/holo_simd_avx2.cpp
  src/holo/fb.cpp
  src/holo/backdrop_cache.cpp
  src/holo/postfx.cpp
  src/holo/stage25d.cpp
  src/holo/mesh3d.cpp
  src/holo/geo.cpp
  src/holo/drafting_pen.cpp
  src/holo/drafting_contour.cpp
  src/holo/drafting_3d.cpp
  src/holo/drafting_geo.cpp
  src/holo/annotation.cpp
  src/holo/viewport.cpp)

if(MSVC)
  set_property(SOURCE src/holo/holo_simd_scalar.cpp APPEND PROPERTY COMPILE_OPTIONS /fp:strict)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  set_property(SOURCE src/holo/holo_simd_scalar.cpp APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=off)
endif()

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
  if(MSVC)
    set_property(SOURCE src/holo/holo_simd_avx2.cpp APPEND PROPERTY COMPILE_OPTIONS /arch:AVX2 /fp:strict)
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_property(SOURCE src/holo/holo_simd_avx2.cpp APPEND PROPERTY COMPILE_OPTIONS -mavx2 -mno-fma -ffp-contract=off)
  endif()
endif()

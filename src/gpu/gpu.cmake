list(APPEND NUSKI_GPU_SOURCES src/gpu/hybrid_presenter.cpp src/gpu/external_vulkan_renderer.cpp)
set(nuski_sdf_common "${CMAKE_CURRENT_SOURCE_DIR}/include/nuski/gfx/sdf_common.h")

if(APPLE)
  set(nuski_msl "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/ui_sdf.metal")
  set(nuski_metal_header "${CMAKE_CURRENT_BINARY_DIR}/ui_sdf_metallib.h")
  execute_process(COMMAND xcrun -sdk macosx --find metal
    RESULT_VARIABLE nuski_metal_rc OUTPUT_QUIET ERROR_QUIET)
  if(nuski_metal_rc EQUAL 0)
    add_custom_command(OUTPUT "${nuski_metal_header}"
      COMMAND xcrun -sdk macosx metal -c "${nuski_msl}" -o ui_sdf.air
      COMMAND xcrun -sdk macosx metallib ui_sdf.air -o ui_sdf.metallib
      COMMAND xxd -i ui_sdf.metallib ui_sdf_metallib.h
      BYPRODUCTS ui_sdf.air ui_sdf.metallib
      DEPENDS "${nuski_msl}" "${nuski_sdf_common}" VERBATIM)
  else()
    add_custom_command(OUTPUT "${nuski_metal_header}"
      COMMAND "${CMAKE_COMMAND}"
        "-DSDF_COMMON=${nuski_sdf_common}"
        "-DMSL_SOURCE=${nuski_msl}"
        "-DOUT_HEADER=${nuski_metal_header}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_metal_source.cmake"
      DEPENDS "${nuski_msl}" "${nuski_sdf_common}"
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_metal_source.cmake" VERBATIM)
  endif()
  list(APPEND NUSKI_GPU_SOURCES src/gpu/metal_presenter.mm "${nuski_metal_header}")
  set_source_files_properties(src/gpu/metal_presenter.mm PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}" COMPILE_OPTIONS "-fobjc-arc")
  cmake_language(DEFER CALL target_link_libraries nuski_gpu PRIVATE
    "-framework Metal" "-framework QuartzCore" "-framework AppKit")
elseif(WIN32)
  find_program(NUSKI_FXC fxc HINTS
    "$ENV{WindowsSdkDir}/bin/$ENV{WindowsSDKVersion}/x64"
    "$ENV{WindowsSdkDir}/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64" REQUIRED)
  list(APPEND NUSKI_GPU_SOURCES src/gpu/d3d12_presenter.cpp)
  set(nuski_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/ui_sdf.hlsl")
  set(nuski_fxc_flags /nologo)
  if(CMAKE_COMPILE_WARNING_AS_ERROR)
    list(APPEND nuski_fxc_flags /WX)
  endif()
  macro(nuski_dxbc stage entry name)
    set(header "${CMAKE_CURRENT_BINARY_DIR}/ui_${name}_${stage}.dxbc.h")
    add_custom_command(OUTPUT "${header}"
      COMMAND "${NUSKI_FXC}" ${nuski_fxc_flags} /T ${stage}_5_1 /E ${stage}${entry} /Vn nuski_${name}_${stage}
        /Fh "${header}" "${nuski_hlsl}"
      DEPENDS "${nuski_hlsl}" "${nuski_sdf_common}" VERBATIM)
    list(APPEND NUSKI_GPU_SOURCES "${header}")
  endmacro()
  foreach(stage IN ITEMS vs ps)
    nuski_dxbc(${stage} Main sdf)
    nuski_dxbc(${stage} Rect rect)
    nuski_dxbc(${stage} Cell cell)
    nuski_dxbc(${stage} Columns columns)
  endforeach()
  set_source_files_properties(src/gpu/d3d12_presenter.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
  cmake_language(DEFER CALL target_link_libraries nuski_gpu PRIVATE d3d12 dxgi)
else()
  list(APPEND NUSKI_GPU_SOURCES src/gpu/vulkan_presenter.cpp)
endif()

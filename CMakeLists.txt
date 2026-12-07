cmake_minimum_required(VERSION 3.21)
project(STEPPreview VERSION 1.0.0 LANGUAGES CXX RC)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
   OR NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
  message(FATAL_ERROR "STEPPreview requires an x64 MSVC toolchain on Windows.")
endif()
option(STEPPREVIEW_BUILD_VIEWER "Build the upstream Qt desktop viewer" OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# Third-party locations (populated by scripts/setup-deps.ps1)
set(DEPS_DIR "${CMAKE_SOURCE_DIR}/deps" CACHE PATH "Third-party root")
set(OpenCASCADE_DIR "${DEPS_DIR}/occt/opencascade-8.0.1-vc14-64/cmake" CACHE PATH "")
set(OCCT_3RDPARTY_DIR "${DEPS_DIR}/occt/3rdparty-vc14-64" CACHE PATH "")

find_package(OpenCASCADE CONFIG REQUIRED
  COMPONENTS FoundationClasses ModelingData ModelingAlgorithms Visualization ApplicationFramework DataExchange)

add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _USE_MATH_DEFINES)
add_compile_options(/utf-8 /MP /W3 /wd4996)

set(OUT_DIR "${CMAKE_BINARY_DIR}/out")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${OUT_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${OUT_DIR}")

# ---------------------------------------------------------------- core (shared by app + thumbnailer)
add_library(stepcore STATIC
  src/core/StepModel.cpp
  src/core/StepModel.h
  src/core/ThumbRenderer.cpp
  src/core/ThumbRenderer.h)
target_include_directories(stepcore PUBLIC src/core)
target_include_directories(stepcore SYSTEM PUBLIC "${OpenCASCADE_INCLUDE_DIR}")
target_link_libraries(stepcore PUBLIC
  TKernel TKMath TKG2d TKG3d TKGeomBase TKGeomAlgo TKBRep TKTopAlgo TKPrim TKShHealing
  TKMesh TKLCAF TKCAF TKXCAF TKDE TKXSBase TKDESTEP TKRWMesh TKService TKV3d TKVCAF)

# ---------------------------------------------------------------- viewer app
if(STEPPREVIEW_BUILD_VIEWER)
list(APPEND CMAKE_PREFIX_PATH "${DEPS_DIR}/qt/6.8.3/msvc2022_64")
find_package(Qt6 REQUIRED COMPONENTS Widgets)
add_executable(StepViewer WIN32
  src/app/main.cpp
  src/app/MainWindow.cpp
  src/app/MainWindow.h
  src/app/OcctWidget.cpp
  src/app/OcctWidget.h
  src/app/Measure.cpp
  src/app/Measure.h
  resources/app.rc)
target_link_libraries(StepViewer PRIVATE stepcore Qt6::Widgets TKOpenGl TKBO)
set_target_properties(StepViewer PROPERTIES AUTOMOC ON)
endif()

# ---------------------------------------------------------------- Explorer thumbnail handler (COM in-proc server)
add_library(StepThumb SHARED
  src/thumb/ThumbProvider.cpp
  src/thumb/WorkerClient.cpp
  src/thumb/StepThumb.def
  resources/thumb.rc)
target_link_libraries(StepThumb PRIVATE shlwapi shell32 advapi32 gdi32 uuid)
target_compile_definitions(StepThumb PRIVATE _WIN32_WINNT=0x0A00)
set_property(TARGET StepThumb PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_library(StepPreview SHARED
  src/thumb/PreviewProvider.cpp
  src/thumb/WorkerClient.cpp
  src/thumb/StepPreview.def)
target_link_libraries(StepPreview PRIVATE shlwapi ole32 uuid user32 gdi32 opengl32)
target_compile_definitions(StepPreview PRIVATE _WIN32_WINNT=0x0A00)
set_property(TARGET StepPreview PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_executable(StepThumbWorker src/thumb/ThumbWorker.cpp)
target_link_libraries(StepThumbWorker PRIVATE stepcore)

# ---------------------------------------------------------------- headless self-test (not shipped)
if(STEPPREVIEW_BUILD_VIEWER)
add_executable(selftest tools/selftest.cpp src/app/Measure.cpp)
target_include_directories(selftest PRIVATE src/app)
target_link_libraries(selftest PRIVATE stepcore Qt6::Core TKBO TKPrim)
set_target_properties(selftest PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test")
endif()

# ---------------------------------------------------------------- deploy runtime next to binaries
set(OCCT_BIN "${OpenCASCADE_BINARY_DIR}")
set(OCCT_RUNTIME_DLLS
  TKernel TKMath TKG2d TKG3d TKGeomBase TKGeomAlgo TKBRep TKTopAlgo TKPrim TKShHealing TKMesh TKHLR TKBO
  TKLCAF TKCAF TKCDF TKXCAF TKDE TKXSBase TKDESTEP TKRWMesh TKService TKV3d TKVCAF)
if(STEPPREVIEW_BUILD_VIEWER)
  list(APPEND OCCT_RUNTIME_DLLS TKOpenGl)
endif()
set(_copy_cmds "")
foreach(dll ${OCCT_RUNTIME_DLLS})
  list(APPEND _copy_cmds COMMAND ${CMAKE_COMMAND} -E copy_if_different "${OCCT_BIN}/${dll}.dll" "${OUT_DIR}")
endforeach()
# 3rd-party DLLs that the prebuilt OCCT binaries import (FFmpeg/OpenVR are linked by TKService but never used here)
file(GLOB THIRDPARTY_DLLS
  "${OCCT_3RDPARTY_DIR}/freetype-*/bin/freetype.dll"
  "${OCCT_3RDPARTY_DIR}/freeimage-*/bin/FreeImage.dll"
  "${OCCT_3RDPARTY_DIR}/tbb-*/bin/tbb12.dll"
  "${OCCT_3RDPARTY_DIR}/msvc-*/vcomp140.dll"
  "${OCCT_3RDPARTY_DIR}/jemalloc-*/bin/jemalloc.dll"
  "${OCCT_3RDPARTY_DIR}/ffmpeg-*/bin/avcodec-*.dll"
  "${OCCT_3RDPARTY_DIR}/ffmpeg-*/bin/avformat-*.dll"
  "${OCCT_3RDPARTY_DIR}/ffmpeg-*/bin/avutil-*.dll"
  "${OCCT_3RDPARTY_DIR}/ffmpeg-*/bin/swscale-*.dll"
  "${OCCT_3RDPARTY_DIR}/openvr-*/bin/win64/openvr_api.dll")
foreach(dll ${THIRDPARTY_DLLS})
  list(APPEND _copy_cmds COMMAND ${CMAKE_COMMAND} -E copy_if_different "${dll}" "${OUT_DIR}")
endforeach()
add_custom_target(deploy_runtime ALL ${_copy_cmds}
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/scripts/register-preview.ps1" "${OUT_DIR}"
  COMMENT "Copying OCCT runtime and preview registration script"
  VERBATIM)
add_dependencies(deploy_runtime StepThumbWorker StepThumb StepPreview)

if(STEPPREVIEW_BUILD_VIEWER)
add_dependencies(deploy_runtime StepViewer)
get_target_property(_qmake Qt6::qmake IMPORTED_LOCATION)
get_filename_component(_qtbin "${_qmake}" DIRECTORY)
add_custom_command(TARGET StepViewer POST_BUILD
  COMMAND "${_qtbin}/windeployqt.exe" --release --no-translations --no-system-d3d-compiler
          --no-opengl-sw --no-system-dxc-compiler --no-compiler-runtime --skip-plugin-types imageformats,iconengines,generic,networkinformation,tls
          "$<TARGET_FILE:StepViewer>"
  COMMENT "Running windeployqt")
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(preview_mesh_test tools/preview_mesh_test.cpp src/thumb/WorkerClient.cpp)
  target_include_directories(preview_mesh_test PRIVATE src/thumb)
  target_compile_definitions(preview_mesh_test PRIVATE _WIN32_WINNT=0x0A00)
  target_link_libraries(preview_mesh_test PRIVATE uuid)
  set_target_properties(preview_mesh_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test")
  add_test(NAME preview_mesh COMMAND preview_mesh_test
    "$<TARGET_FILE:StepPreview>" "${CMAKE_CURRENT_SOURCE_DIR}/samples/test_assembly.step")
  add_executable(thumbnail_test tools/thumbnail_test.cpp)
  target_link_libraries(thumbnail_test PRIVATE ole32 shlwapi gdi32 uuid)
  foreach(sample screw linkrods test_assembly)
    add_test(NAME thumbnail_${sample} COMMAND thumbnail_test
      "$<TARGET_FILE:StepThumb>" "${CMAKE_CURRENT_SOURCE_DIR}/samples/${sample}.step")
  endforeach()
endif()

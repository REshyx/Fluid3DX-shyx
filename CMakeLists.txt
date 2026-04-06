cmake_minimum_required(VERSION 3.15)
if(MSVC)
	project(FluidX3D LANGUAGES CXX RC)
else()
	project(FluidX3D LANGUAGES CXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(FLUIDX3D_SOURCES
	src/graphics.cpp
	src/info.cpp
	src/kernel.cpp
	src/lbm.cpp
	src/lodepng.cpp
	src/main.cpp
	src/setup.cpp
	src/shapes.cpp
)

add_executable(FluidX3D ${FLUIDX3D_SOURCES})

find_package(Threads REQUIRED)
target_link_libraries(FluidX3D PRIVATE Threads::Threads)

# Match FluidX3D.vcxproj / makefile: binaries next to the repo (bin/, temp/)
set(_fluidx3d_out "${CMAKE_SOURCE_DIR}/bin")
set_target_properties(FluidX3D PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${_fluidx3d_out}"
	RUNTIME_OUTPUT_DIRECTORY_DEBUG "${_fluidx3d_out}"
	RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_fluidx3d_out}"
	RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${_fluidx3d_out}"
	RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${_fluidx3d_out}"
)

if(MSVC)
	target_compile_options(FluidX3D PRIVATE
		/fp:fast
		/MP
		/wd26451
		/wd6386
	)
	target_sources(FluidX3D PRIVATE src/resource.rc)
else()
	target_compile_options(FluidX3D PRIVATE -Wno-comment -O2)
endif()

# --- OpenCL ---
if(WIN32)
	target_include_directories(FluidX3D PRIVATE "${CMAKE_SOURCE_DIR}/src/OpenCL/include")
	target_link_directories(FluidX3D PRIVATE "${CMAKE_SOURCE_DIR}/src/OpenCL/lib")
	target_link_libraries(FluidX3D PRIVATE OpenCL)
elseif(APPLE)
	find_package(OpenCL REQUIRED)
	target_link_libraries(FluidX3D PRIVATE OpenCL::OpenCL)
else()
	find_package(OpenCL QUIET)
	if(OpenCL_FOUND AND TARGET OpenCL::OpenCL)
		target_link_libraries(FluidX3D PRIVATE OpenCL::OpenCL)
	else()
		target_include_directories(FluidX3D PRIVATE "${CMAKE_SOURCE_DIR}/src/OpenCL/include")
		target_link_directories(FluidX3D PRIVATE "${CMAKE_SOURCE_DIR}/src/OpenCL/lib")
		target_link_libraries(FluidX3D PRIVATE OpenCL)
	endif()
endif()

# X11 is only required when INTERACTIVE_GRAPHICS is enabled in defines.hpp (Linux/macOS path in graphics.cpp).
option(FLUIDX3D_WITH_X11 "Link X11 for INTERACTIVE_GRAPHICS on Linux or macOS" ON)

if(FLUIDX3D_WITH_X11 AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
	target_link_directories(FluidX3D PRIVATE "${CMAKE_SOURCE_DIR}/src/X11/lib")
	target_link_libraries(FluidX3D PRIVATE X11 Xrandr)
elseif(FLUIDX3D_WITH_X11 AND APPLE)
	find_library(FLUIDX3D_X11_LIB X11 PATHS /opt/X11/lib /usr/X11/lib /usr/local/lib)
	find_library(FLUIDX3D_XRANDR_LIB Xrandr PATHS /opt/X11/lib /usr/X11/lib /usr/local/lib)
	if(FLUIDX3D_X11_LIB AND FLUIDX3D_XRANDR_LIB)
		target_link_libraries(FluidX3D PRIVATE ${FLUIDX3D_X11_LIB} ${FLUIDX3D_XRANDR_LIB})
	else()
		message(WARNING "FluidX3D: X11/Xrandr not found (install XQuartz for INTERACTIVE_GRAPHICS). Build continues without X11.")
	endif()
endif()

# Standalone tool: merge per-timestep flags/rho/u legacy VTK files from FluidX3D (key O export) -> bin/mergeVtk.exe
add_executable(mergeVtk tools/fluidx3d_vtk_merge.cpp)
set_target_properties(mergeVtk PROPERTIES
	OUTPUT_NAME mergeVtk
	RUNTIME_OUTPUT_DIRECTORY "${_fluidx3d_out}"
	RUNTIME_OUTPUT_DIRECTORY_DEBUG "${_fluidx3d_out}"
	RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_fluidx3d_out}"
	RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${_fluidx3d_out}"
	RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${_fluidx3d_out}"
)
if(MSVC)
	target_compile_options(mergeVtk PRIVATE /W3)
else()
	target_compile_options(mergeVtk PRIVATE -Wall -Wextra -O2)
endif()

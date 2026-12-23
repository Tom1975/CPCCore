cmake_minimum_required(VERSION 3.16)
project(CPCCoreEmu)

file( GLOB SRCS
	"*.cpp" 
	)

file( GLOB HEADERS
	"*.h" "*.hpp"
)

set (EXTRA
    ../.github/workflows/build_macos.yml
    ../.github/workflows/build_ubuntu.yml
    ../.github/workflows/build_windows.yml
    ../.github/workflows/test_ubuntu.yml
    ../.github/workflows/test_windows.yml
   )

set (CONFIG
   Keyboards/101_keyboard
   Keyboards/101_keyboard_win
   Keyboards/101_keyboard_linux
   )

source_group("Github Action" FILES ${EXTRA} )
source_group("Keyboards" FILES ${CONFIG} )

list(REMOVE_ITEM SRCS ${CMAKE_CURRENT_SOURCE_DIR}/rand.cpp)

#Fichier ressource
MESSAGE ("CMAKE_CURRENT_BINARY_DIR =" ${CMAKE_CURRENT_BINARY_DIR})
include_directories(${INSTALL_INC_DIR}  ${CMAKE_CURRENT_BINARY_DIR}/../zlib)
add_library(CPCCoreEmu ${SRCS} ${HEADERS} ${EXTRA} ${CONFIG} )
target_include_directories( CPCCoreEmu PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../zlib ${CMAKE_CURRENT_BINARY_DIR}/../zlib ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(CPCCoreEmu PROPERTIES POSITION_INDEPENDENT_CODE ON)
# HostNetwork (the WiFi of the M4 Board) : Winsock on Windows.
# A host without sockets nor threads (bare metal) builds it without : the M4 Board then answers as a card without WiFi.
option(CPCCORE_NO_HOST_NETWORK "Build without host sockets and threads for the network of the M4 Board" OFF)
if (CPCCORE_NO_HOST_NETWORK)
   target_compile_definitions(CPCCoreEmu PUBLIC CPCCORE_NO_HOST_NETWORK)
elseif (WIN32)
   target_link_libraries(CPCCoreEmu PUBLIC ws2_32)
endif()

# An embedder that writes the CPC key matrix itself never reads the host
# scancode tables, so it has no use for the per-OS Keyboards/ data files. Off by
# default: the normal build keeps loading them exactly as before.
option(CPCCORE_NO_HOST_KEYBOARD "Do not load the host scancode maps from Keyboards/" OFF)
if (CPCCORE_NO_HOST_KEYBOARD)
   target_compile_definitions(CPCCoreEmu PUBLIC CPCCORE_NO_HOST_KEYBOARD)
endif()

set(CompilerFlags
        CMAKE_CXX_FLAGS
        CMAKE_CXX_FLAGS_DEBUG
        CMAKE_CXX_FLAGS_RELEASE
        CMAKE_CXX_FLAGS_RELWITHDEBINFO
        CMAKE_C_FLAGS
        CMAKE_C_FLAGS_DEBUG
        CMAKE_C_FLAGS_RELEASE
        )

target_compile_features(CPCCoreEmu PRIVATE cxx_std_17)


IF(MSVC)
   set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /std:c++17")  
   target_link_options(CPCCoreEmu PRIVATE /DEBUG)
   ADD_DEFINITIONS(/arch:SSE2)
   set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO} /Ot /Ob2 /GL /Gs- /GS- /Gy /Oi /DVERSION=${VERSION} /DBUILD_NUMBER=${BUILD_NUMBER}")
   set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /Ot /Ob2 /GL /Gs- /GS- /Gy /Oi /DVERSION=${VERSION} /DBUILD_NUMBER=${BUILD_NUMBER}")
   # /GL objects need link-time code generation. Without /LTCG on the
   # executable that links this library, the linker discovers them, restarts
   # the link with /LTCG and says so. INTERFACE hands the option to every
   # consumer (unit tests, Sugarbox frontends).
   target_link_options(CPCCoreEmu INTERFACE $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:/LTCG>)
ELSE()
   # The same whole program optimisation with GCC / Clang (link-time optimisation) : the components call each
   # other on every clock (CRTC -> GATE ARRAY -> monitor, signals), across source files. The objects of the
   # library hold the intermediate code only : every executable that links it links with -flto (INTERFACE).
   include(CheckIPOSupported)
   check_ipo_supported(RESULT cpccore_ipo OUTPUT cpccore_ipo_output LANGUAGES CXX)
   if (cpccore_ipo)
      set_property(TARGET CPCCoreEmu PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
      set_property(TARGET CPCCoreEmu PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
      if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
         target_link_options(CPCCoreEmu INTERFACE $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:-flto=auto>)
      else()
         target_link_options(CPCCoreEmu INTERFACE $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:-flto>)
      endif()
   else()
      message(STATUS "CPCCoreEmu : no link-time optimisation (${cpccore_ipo_output})")
   endif()
ENDIF(MSVC)

# Profile guided optimisation (GCC) : the branches of the components depend on the state of the machine, the
# compiler places them better with a profile. Two builds in the same build directory :
#  - CPCCORE_PGO=GENERATE : instrumented library ; a run (the PerfBench tests) writes the profile into
#    CPCCORE_PGO_DIR ;
#  - CPCCORE_PGO=USE : the library built with this profile.
# Same results as without (the code is placed differently, the computations are the same).
set(CPCCORE_PGO "" CACHE STRING "Profile guided optimisation (GCC) : GENERATE, USE or empty")
set(CPCCORE_PGO_DIR "${CMAKE_BINARY_DIR}/pgo" CACHE PATH "Directory of the profile of CPCCORE_PGO")
if (CPCCORE_PGO)
   if (NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
      message(WARNING "CPCCORE_PGO : GCC only, ignored")
   elseif (CPCCORE_PGO STREQUAL "GENERATE")
      target_compile_options(CPCCoreEmu PRIVATE -fprofile-generate -fprofile-update=single "-fprofile-dir=${CPCCORE_PGO_DIR}")
      target_link_options(CPCCoreEmu INTERFACE -fprofile-generate)
   elseif (CPCCORE_PGO STREQUAL "USE")
      target_compile_options(CPCCoreEmu PRIVATE -fprofile-use -fprofile-correction -Wno-missing-profile "-fprofile-dir=${CPCCORE_PGO_DIR}")
   else()
      message(FATAL_ERROR "CPCCORE_PGO : GENERATE, USE or empty, not ${CPCCORE_PGO}")
   endif()
endif()


if (USE_SHARED_CRT)
else()
   foreach(CompilerFlag ${CompilerFlags})
     string(REPLACE "/MD" "/MT" ${CompilerFlag} "${${CompilerFlag}}")
   endforeach()
endif()

if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
	set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} --std=c++17")
endif()

install ( DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Keyboards" DESTINATION .) 
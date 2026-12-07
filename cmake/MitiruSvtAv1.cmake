# SVT-AV1 (external/svt-av1、BSD-3-Clause-Clear と AOM の特許の許諾) で、撮った PNG の連番を AV1 の WebM にする道具 mitiru_av1。
# host とゲームには入らない。
#
# SVT-AV1 の CMakeLists は BUILD_SHARED_LIBS を ON の option として置き、C と C++ の規格も決め打つので、エンジンの木に混ぜず
# ExternalProject で別に組む。速さのために Release で組み、CRT だけエンジンの build に合わせる (Debug の道具とも link できる)。
# NASM があれば SIMD の速い版、無ければ C だけの遅い版になる (MITIRU_NASM で場所を渡せる)。

option(MITIRU_WITH_AV1_ENCODE "撮った PNG の連番を AV1 の WebM にする道具 mitiru_av1 を SVT-AV1 で組む (要 external/svt-av1)" OFF)
if(NOT MITIRU_WITH_AV1_ENCODE)
	return()
endif()
set(_svt "${CMAKE_CURRENT_SOURCE_DIR}/external/svt-av1")
if(NOT EXISTS "${_svt}/Source/API/EbSvtAv1Enc.h" OR NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/libwebm/mkvmuxer/mkvmuxer.cc")
	message(WARNING "MITIRU_WITH_AV1_ENCODE=ON ですが external/svt-av1 か libwebm の mkvmuxer がありません。mitiru_av1 なしで組みます")
	set(MITIRU_WITH_AV1_ENCODE OFF CACHE BOOL "" FORCE)
	return()
endif()

include(ExternalProject)
find_program(MITIRU_NASM NAMES nasm)
set(_svt_simd -DCOMPILE_C_ONLY=ON)
if(MITIRU_NASM)
	set(_svt_simd -DCMAKE_ASM_NASM_COMPILER=${MITIRU_NASM})
endif()
set(_svt_crt MultiThreadedDLL)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
	set(_svt_crt MultiThreadedDebugDLL)
endif()
set(_svt_install "${CMAKE_BINARY_DIR}/svtav1/install")
set(_svt_lib "${_svt_install}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}SvtAv1Enc${CMAKE_STATIC_LIBRARY_SUFFIX}")
ExternalProject_Add(mitiru_svtav1_build
	SOURCE_DIR "${_svt}"
	BINARY_DIR "${CMAKE_BINARY_DIR}/svtav1/build"
	INSTALL_DIR "${_svt_install}"
	CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DBUILD_APPS=OFF -DBUILD_TESTING=OFF -DREPRODUCIBLE_BUILDS=ON
	           -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DCMAKE_MSVC_RUNTIME_LIBRARY=${_svt_crt}
	           -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR> -DCMAKE_INSTALL_LIBDIR=lib ${_svt_simd}
	BUILD_BYPRODUCTS "${_svt_lib}"
	EXCLUDE_FROM_ALL TRUE)
file(MAKE_DIRECTORY "${_svt_install}/include/svt-av1")
add_library(mitiru_svtav1 STATIC IMPORTED GLOBAL)
set_target_properties(mitiru_svtav1 PROPERTIES IMPORTED_LOCATION "${_svt_lib}"
	INTERFACE_INCLUDE_DIRECTORIES "${_svt_install}/include/svt-av1" INTERFACE_COMPILE_DEFINITIONS MITIRU_HAS_AV1_ENCODE=1)
add_dependencies(mitiru_svtav1 mitiru_svtav1_build)

# libwebm の書き出し側 (mkvmuxer)。読む側 (mkvparser) と同じ commit から取った (external/libwebm/PROVENANCE.txt)
set(_webm "${CMAKE_CURRENT_SOURCE_DIR}/external/libwebm")
add_library(mitiru_webm_mux STATIC
	"${_webm}/mkvmuxer/mkvmuxer.cc" "${_webm}/mkvmuxer/mkvmuxerutil.cc" "${_webm}/mkvmuxer/mkvwriter.cc")
target_include_directories(mitiru_webm_mux PUBLIC "${_webm}")
# 試験が書いた WebM を読み直すのに mkvparser も使う。動画の再生 (MITIRU_WITH_VIDEO) が組んでいればそれを、無ければここで組む
if(TARGET mitiru_webm)
	target_link_libraries(mitiru_webm_mux PUBLIC mitiru_webm)
else()
	target_sources(mitiru_webm_mux PRIVATE "${_webm}/mkvparser/mkvparser.cc" "${_webm}/mkvparser/mkvreader.cc")
endif()
if(MSVC)
	target_compile_options(mitiru_webm_mux PRIVATE /W0 /FS)
endif()
if(MITIRU_NASM)
	message(STATUS "AV1 encode enabled - mitiru_av1 through SVT-AV1 (SIMD, NASM: ${MITIRU_NASM})")
else()
	message(STATUS "AV1 encode enabled - mitiru_av1 through SVT-AV1 (C only; pass MITIRU_NASM for the fast build)")
endif()

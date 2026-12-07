# ThorVG (external/thorvg、MIT) で RmlUi の <lottie> を描く。MitiruRmlUi.cmake が mitiru_ui_rml を作った後に読む
#
# ThorVG は meson で組む作りなので、要る分 (CPU の描画と Lottie の読み込み) のソースをここで並べる。
# 外したもの: Lottie の expressions (JerryScript を抱える。UI に JS を入れない、ADR 0051)、スレッド (描き終わりの
# 順を固定する)、SIMD (AVX2 の有無で画素が変わらないようにする)、ファイルの読み込み (エンジンの読み込みを通す)、
# 画像と文字の読み込み (Lottie の中の画像と文字の層は描かない)。

option(MITIRU_WITH_LOTTIE "RmlUi の <lottie src> を ThorVG で描く (要 external/thorvg)" OFF)
if(NOT MITIRU_WITH_LOTTIE)
	return()
endif()
set(_tvg "${CMAKE_CURRENT_SOURCE_DIR}/external/thorvg")
if(NOT EXISTS "${_tvg}/inc/thorvg.h")
	message(WARNING "MITIRU_WITH_LOTTIE=ON ですが external/thorvg がありません (git submodule update --init external/thorvg)。Lottie なしで組みます")
	set(MITIRU_WITH_LOTTIE OFF CACHE BOOL "" FORCE)
	return()
endif()
if(NOT TARGET mitiru_ui_rml)
	message(WARNING "MITIRU_WITH_LOTTIE は RmlUi の UI 層 (Windows) が要ります。Lottie なしで組みます")
	return()
endif()

file(READ "${_tvg}/meson.build" _tvg_meson)
string(REGEX MATCH "version : '([0-9.]+)'" _ "${_tvg_meson}")
set(_tvg_version "${CMAKE_MATCH_1}")
set(_tvg_config "${CMAKE_CURRENT_BINARY_DIR}/thorvg_config")
file(WRITE "${_tvg_config}/config.h.in"
	"#pragma once\n"
	"#define THORVG_VERSION_STRING \"${_tvg_version}\"\n"
	"#define THORVG_CPU_ENGINE_SUPPORT 1\n"
	"#define THORVG_LOTTIE_LOADER_SUPPORT 1\n"
	"#define WIN32_LEAN_AND_MEAN 1\n")
configure_file("${_tvg_config}/config.h.in" "${_tvg_config}/config.h" COPYONLY)

file(GLOB _tvg_src CONFIGURE_DEPENDS
	"${_tvg}/src/common/*.cpp"
	"${_tvg}/src/renderer/*.cpp"
	"${_tvg}/src/renderer/cpu_engine/*.cpp"
	"${_tvg}/src/modules/raw/*.cpp"
	"${_tvg}/src/modules/lottie/*.cpp")
# tvgInitializer.cpp はプログラム全体の operator new / delete を std::malloc / free で置き換えている。host の数える new
# (CountingNew.hpp) と二重になり、置き換えなくても MSVC の既定の new は malloc に行くので、その 4 つを外した写しを組む
set(_tvg_init "${_tvg}/src/renderer/tvgInitializer.cpp")
list(REMOVE_ITEM _tvg_src "${_tvg_init}")
file(READ "${_tvg_init}" _tvg_init_text)
string(REGEX REPLACE "void\\*? *operator (new|delete)(\\[\\])?\\([^)]*\\)[^{;]*\\{[^}]*\\}" "" _tvg_init_text "${_tvg_init_text}")
if(_tvg_init_text MATCHES "operator (new|delete)")
	message(FATAL_ERROR "ThorVG の tvgInitializer.cpp の operator new / delete を外せませんでした。cmake/MitiruThorVG.cmake の式を見直してください")
endif()
file(WRITE "${_tvg_config}/tvgInitializer.cpp.in" "${_tvg_init_text}")
configure_file("${_tvg_config}/tvgInitializer.cpp.in" "${_tvg_config}/tvgInitializer.cpp" COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_tvg_init}")
add_library(mitiru_thorvg STATIC ${_tvg_src} "${_tvg_config}/tvgInitializer.cpp")
target_include_directories(mitiru_thorvg
	PUBLIC "${_tvg}/inc"
	PRIVATE "${_tvg_config}" "${_tvg}/src/common" "${_tvg}/src/renderer" "${_tvg}/src/renderer/cpu_engine"
	        "${_tvg}/src/modules" "${_tvg}/src/modules/raw" "${_tvg}/src/modules/lottie")
target_compile_definitions(mitiru_thorvg PUBLIC TVG_STATIC PRIVATE NOMINMAX)
target_compile_definitions(mitiru_thorvg INTERFACE MITIRU_HAS_LOTTIE=1)
target_compile_features(mitiru_thorvg PRIVATE cxx_std_14)
if(MSVC)
	target_compile_options(mitiru_thorvg PRIVATE /W0 /utf-8 /FS)
endif()

target_sources(mitiru_ui_rml PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/ui_rml/RmlLottieElement.cpp")
target_link_libraries(mitiru_ui_rml PUBLIC mitiru_thorvg)
message(STATUS "Lottie enabled - RmlUi's <lottie src> through ThorVG ${_tvg_version} (CPU, no expressions)")

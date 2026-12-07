# Manifold (external/manifold、Apache-2.0) でメッシュのブーリアン演算と SDF のメッシュ化をする。使うのは道具の mitiru_shape だけで、
# host とゲームには入らない。
#
# Manifold の CMakeLists は BUILD_SHARED_LIBS を ON の option として置き、エンジン全体の既定を変えてしまうので、
# add_subdirectory せずにソースを並べる。外したもの: 並列 (TBB)、2D の断面 (Clipper2 を取りに行く)、Python と JS の bindings。

option(MITIRU_WITH_MANIFOLD "メッシュのブーリアン演算の道具 mitiru_shape を Manifold で組む (要 external/manifold)" OFF)
if(NOT MITIRU_WITH_MANIFOLD)
	return()
endif()
set(_mf "${CMAKE_CURRENT_SOURCE_DIR}/external/manifold")
if(NOT EXISTS "${_mf}/include/manifold/manifold.h")
	message(WARNING "MITIRU_WITH_MANIFOLD=ON ですが external/manifold がありません (git submodule update --init external/manifold)。mitiru_shape なしで組みます")
	set(MITIRU_WITH_MANIFOLD OFF CACHE BOOL "" FORCE)
	return()
endif()

set(_mf_src boolean3 boolean_result constructors csg_tree edge_op execution_impl face_op impl manifold minkowski polygon
	properties quickhull sdf smoothing sort subdivision tree2d)
list(TRANSFORM _mf_src PREPEND "${_mf}/src/")
list(TRANSFORM _mf_src APPEND ".cpp")
add_library(mitiru_manifold STATIC ${_mf_src})
target_include_directories(mitiru_manifold PUBLIC "${_mf}/include" PRIVATE "${_mf}/src")
# 並列なしは -1 (Manifold の CMakeLists と同じ値)。結果の順が走らせるたびに変わらない
target_compile_definitions(mitiru_manifold PUBLIC MANIFOLD_PAR=-1 INTERFACE MITIRU_HAS_MANIFOLD=1)
target_compile_features(mitiru_manifold PUBLIC cxx_std_17)
if(MSVC)
	target_compile_options(mitiru_manifold PRIVATE /DNOMINMAX /bigobj /fp:precise /W0 /utf-8 /FS)
endif()
message(STATUS "Manifold enabled - mitiru_shape (mesh booleans and SDF meshing)")

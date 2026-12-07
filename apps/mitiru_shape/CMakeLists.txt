# mitiru_shape: 形の宣言 (JSON) から閉じたメッシュの GLB を作るコンソールの道具 (docs/SHAPE_TOOL.md)。MITIRU_WITH_MANIFOLD の build だけ
add_executable(mitiru_shape main.cpp)
mitiru_use_utf8_codepage(mitiru_shape)
target_link_libraries(mitiru_shape PRIVATE mitiru::mitiru mitiru_manifold)
target_compile_features(mitiru_shape PRIVATE cxx_std_20)
if(MSVC)
	target_compile_options(mitiru_shape PRIVATE /utf-8)
endif()

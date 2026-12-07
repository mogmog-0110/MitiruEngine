# mitiru_av1: --capture-dir の PNG 連番から AV1 の WebM を作る後処理の道具 (docs/VIDEO_EXPORT.md)。MITIRU_WITH_AV1_ENCODE の build だけ
add_executable(mitiru_av1 main.cpp)
mitiru_use_utf8_codepage(mitiru_av1)
target_link_libraries(mitiru_av1 PRIVATE mitiru::mitiru mitiru_svtav1 mitiru_webm_mux)
target_compile_features(mitiru_av1 PRIVATE cxx_std_20)
if(MSVC)
	target_compile_options(mitiru_av1 PRIVATE /utf-8)
endif()

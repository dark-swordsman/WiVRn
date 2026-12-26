if(WIVRN_BUILD_DISSECTOR)
	add_subdirectory(wireshark)
endif()

if (WIVRN_BUILD_WIVRNCTL)
	add_subdirectory(wivrnctl)
endif()

if (WIVRN_BUILD_SIM)
	add_executable(fake_server sim/fake_server.cpp)
	target_link_libraries(fake_server wivrn-common glm::glm)
	target_compile_options(fake_server PRIVATE -O3 -ffast-math) # drawn on the processor

	# Menu labels and positions for the test runner
	target_compile_definitions(wivrn-imgui PUBLIC IMGUI_ENABLE_TEST_ENGINE WIVRN_SIM)
	target_sources(wivrn PRIVATE sim/ui_labels.cpp)
endif()

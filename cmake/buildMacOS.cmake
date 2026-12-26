function("buildMacOS")
	list(APPEND PROJECT_SOURCES
		audio/backend/coreaudio.c
		system/macos/macos.m
	)

	add_definitions(-DMACOS -g)
	add_executable(${CMAKE_PROJECT_NAME} ${PROJECT_SOURCES})
	set_source_files_properties(system/macos/macos.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
	set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES BUILD_RPATH "@executable_path/../Frameworks")

	target_link_libraries(
		${CMAKE_PROJECT_NAME} PUBLIC
		Vulkan::Vulkan
		OpenXR::openxr_loader
		Vorbis::vorbisfile
		"-framework Cocoa"
		"-framework QuartzCore"
		"-framework AudioToolbox"
		c++
	)
endFunction()

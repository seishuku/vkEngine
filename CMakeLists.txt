cmake_minimum_required (VERSION 3.10)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED True)

project("vkEngine" LANGUAGES C VERSION 0.0.7)

if(APPLE)
	enable_language(OBJC)
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include("fetchDeps")
include("buildShaders")

fetchDeps()

set(PROJECT_SOURCES
	"audio/audio.c"
	"audio/acoustics.c"
	"audio/acoustic_mixer.c"
	"audio/dsp.c"
	"audio/music.c"
	"audio/qoa.c"
	"audio/sfx.c"
	"audio/wave.c"
	"camera/camera.c"
	"console/console.c"
	"font/font.c"
	"game/asteroids.c"
	"game/character.c"
	"game/enemy.c"
	"game/menu.c"
	"image/image.c"
	"image/qoi.c"
	"image/tga.c"
	"input/input.c"
	"lights/lights.c"
	"math/frustum.c"
	"math/math.c"
	"math/matrix.c"
	"math/quat.c"
	"math/vec2.c"
	"math/vec3.c"
	"math/vec4.c"
	"model/banim.c"
	"model/bmodel.c"
	"network/net_entity.c"
	"network/net_host.c"
	"network/net_replication.c"
	"network/network.c"
	"physics/attractors.c"
	"physics/collision.c"
	"physics/constraint.c"
	"physics/integration.c"
	"physics/particle.c"
	"physics/solver.c"
	"pipelines/composite.c"
	"pipelines/cube.c"
	"pipelines/lighting.c"
	"pipelines/line.c"
	"pipelines/linegraph.c"
	"pipelines/postprocess/bloom.c"
	"pipelines/postprocess/summed_area.c"
	"pipelines/shadow.c"
	"pipelines/skybox.c"
	"pipelines/sphere.c"
	"pipelines/triangle.c"
	"pipelines/volume.c"
	"system/memzone.c"
	"system/threads.c"
	"ui/bargraph.c"
	"ui/button.c"
	"ui/checkbox.c"
	"ui/cursor.c"
	"ui/edittext.c"
	"ui/sprite.c"
	"ui/text.c"
	"ui/ui.c"
	"ui/virtualstick.c"
	"ui/window.c"
	"utils/animation.c"
	"utils/base64.c"
	"utils/bvh.c"
	"utils/config.c"
	"utils/entitylist.c"
	"utils/event.c"
	"utils/ik.c"
	"utils/id.c"
	"utils/list.c"
	"utils/loadingscreen.c"
	"utils/parser.c"
	"utils/pipeline.c"
	"utils/postprocess.c"
	"utils/precorder.c"
	"utils/spvparse.c"
	"utils/tokenizer.c"
	"vr/vr.c"
	"vulkan/vulkan_buffer.c"
	"vulkan/vulkan_context.c"
	"vulkan/vulkan_descriptorset.c"
	"vulkan/vulkan_heaps.c"
	"vulkan/vulkan_instance.c"
	"vulkan/vulkan_mem.c"
	"vulkan/vulkan_pipeline.c"
	"vulkan/vulkan_swapchain.c"
	"assetmanager.c"
	"engine.c"
	"render.c"
)

if(CMAKE_BUILD_TYPE MATCHES "Debug")
	add_definitions(-D_DEBUG)
endif()

if(CMAKE_SYSTEM_NAME MATCHES "Windows")
	include("buildWindows")
	buildWindows()
elseif(CMAKE_SYSTEM_NAME MATCHES "Linux")
	include("buildLinux")
	buildLinux()
elseif(CMAKE_SYSTEM_NAME MATCHES "Android")
	include("buildAndroid")
	buildAndroid()
elseif(CMAKE_SYSTEM_NAME MATCHES "Darwin")
	include("buildMacOS")
	buildMacOS()
endif()

buildShaders()

install(TARGETS ${CMAKE_PROJECT_NAME} DESTINATION .)

install(DIRECTORY assets/ DESTINATION assets)
install(FILES config.ini README.md LICENSE DESTINATION .)

include(InstallRequiredSystemLibraries)

set(CPACK_PACKAGE_NAME "vkEngine")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_CONTACT "nitrogl@gmail.com")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "vkEngine - Not a demo, demo.")
set(CPACK_PACKAGE_VENDOR "NitroGL")

if(CMAKE_SYSTEM_NAME MATCHES "Windows")
    set(CPACK_GENERATOR "ZIP")
elseif(CMAKE_SYSTEM_NAME MATCHES "Linux")
    set(CPACK_GENERATOR "TGZ")
elseif(CMAKE_SYSTEM_NAME MATCHES "Android")
	message("???")
endif()

set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")

include(CPack)

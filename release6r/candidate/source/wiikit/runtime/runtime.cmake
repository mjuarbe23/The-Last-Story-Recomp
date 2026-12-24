# The wiikit runtime, included by the generated CMakeLists.txt.
#   wiikit_core  guest memory, dispatch, hooks, the address space above 0xC0000000
#   wiikit_stub  no hardware: tests that only call the game's own code
#   wiikit_hw    the Wii replaced: OS threads and interrupts, the hardware
#                registers, IOS, the renderer (SDL3, OpenGL 4.5), the audio
#                mixer and output (SDL3); with
#                wiiboot, the game boots
# A target links wiikit_core, one of stub/hw, then recomp.
set(_rt ${CMAKE_CURRENT_LIST_DIR})
add_library(wiikit_core OBJECT ${_rt}/core.cpp ${_rt}/mem.cpp ${_rt}/rso.cpp)
add_library(wiikit_stub OBJECT ${_rt}/services_stub.cpp)
add_library(wiikit_hw OBJECT ${_rt}/os.cpp ${_rt}/hw.cpp ${_rt}/gx.cpp ${_rt}/ios.cpp ${_rt}/sysconf.cpp
            ${_rt}/disc.cpp ${_rt}/boot.cpp ${_rt}/wpad.cpp ${_rt}/ax.cpp ${_rt}/audio.cpp
            ${_rt}/video.cpp ${_rt}/gxshader.cpp ${_rt}/gxtex.cpp
            ${_rt}/gx_render_commands.cpp
            ${_rt}/tls_vk_live_bridge.cpp ${_rt}/tls_vk_live_raster.cpp)
# Native test is an explicit isolated build, using installed Vulkan headers.
option(TLS_NATIVE_VULKAN "Enable isolated native Vulkan renderer" OFF)
if(TLS_NATIVE_VULKAN)
  find_path(TLS_VULKAN_INCLUDE_DIR vulkan/vulkan.h HINTS "$ENV{VULKAN_SDK}/Include" REQUIRED)
  target_include_directories(wiikit_hw PRIVATE ${TLS_VULKAN_INCLUDE_DIR})
  target_compile_definitions(wiikit_hw PRIVATE TLS_NATIVE_VULKAN=1)
  target_sources(wiikit_hw PRIVATE
    ${_rt}/tls_vk_wsi.cpp ${_rt}/tls_vk_device.cpp ${_rt}/tls_vk_swapchain.cpp
    ${_rt}/tls_vk_frame_scheduler.cpp ${_rt}/tls_vk_present_compositor.cpp
    ${_rt}/tls_vk_xfb_capture.cpp ${_rt}/tls_vk_xfb_images.cpp
    ${_rt}/tls_vk_native_presenter.cpp ${_rt}/tls_vk_gx_record_player.cpp
    ${_rt}/tls_vk_runtime_shaders.cpp)
endif()
find_package(SDL3 REQUIRED CONFIG)
target_link_libraries(wiikit_hw PUBLIC SDL3::SDL3)
foreach(t wiikit_core wiikit_stub wiikit_hw)
  target_include_directories(${t} PUBLIC ${_rt})
endforeach()
add_executable(wiiboot ${_rt}/wiiboot.cpp)
target_link_libraries(wiiboot wiikit_core wiikit_hw recomp)
if(WIN32)
  target_link_libraries(wiiboot winmm)
endif()

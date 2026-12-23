idf_component_register(SRCS "app_main.c" "asha_link.c" "console.c" "settings.c" "stream.c" "usb_descriptors.c" "usb_sound.c"
                            "core/activity.c" "core/asha_proto.c" "core/clock_loop.c" "core/downsample.c" "core/fade.c"
                       INCLUDE_DIRS "." "core"
                       PRIV_REQUIRES bt nvs_flash esp_timer esp_driver_gpio esp_hw_support tinyusb g722
                                     nimble_central_utils
                       # The descriptor and audio callbacks are only referenced from TinyUSB, linked after.
                       WHOLE_ARCHIVE)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra)
set_source_files_properties("core/downsample.c" PROPERTIES COMPILE_OPTIONS "-O3")

# TinyUSB reads tusb_config.h from this folder.
idf_component_get_property(tusb_lib tinyusb COMPONENT_LIB)
target_include_directories(${tusb_lib} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

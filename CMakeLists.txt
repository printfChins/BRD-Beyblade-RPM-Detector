cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
# Firmware version: version.txt (read by ESP-IDF into PROJECT_VER).
project(BRD_BPX)

idf_build_get_property(bpx_python PYTHON)
idf_build_get_property(bpx_chip IDF_TARGET)
get_target_property(bpx_flash_inputs flash MANUALLY_ADDED_DEPENDENCIES)
set(bpx_usb_image "${CMAKE_BINARY_DIR}/BRD_BPX_USB.bin")

# Full 4 MB image for USB flashing (bootloader, partition table, OTA data and app).
add_custom_target(bpx_usb_image ALL
    COMMAND "${bpx_python}" -m esptool --chip "${bpx_chip}" merge_bin --format raw
            --fill-flash-size 4MB -o "${bpx_usb_image}.tmp" @flash_args
    COMMAND "${CMAKE_COMMAND}" -E rename "${bpx_usb_image}.tmp" "${bpx_usb_image}"
    BYPRODUCTS "${bpx_usb_image}"
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    COMMENT "Generating BRD_BPX_USB.bin"
    VERBATIM)
add_dependencies(bpx_usb_image ${bpx_flash_inputs})

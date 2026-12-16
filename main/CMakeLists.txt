idf_component_register(SRC_DIRS "."
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES app_update bt esp_adc esp_driver_gpio esp_driver_i2c
                                     esp_driver_usb_serial_jtag
                                     esp_hw_support esp_partition esp_pm esp_timer mbedtls nvs_flash)

idf_build_get_property(project_ver PROJECT_VER)
target_compile_definitions(${COMPONENT_LIB} PRIVATE PROJECT_FIRMWARE_VERSION="${project_ver}")

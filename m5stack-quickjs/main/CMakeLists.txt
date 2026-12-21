idf_component_register(
    SRCS "main.c"
         "quickjs.c"
         "cutils.c"
         "libregexp.c"
         "libunicode.c"
         # libbf.c omitted: only used when CONFIG_BIGNUM=y (off here; it also
         # fails -Os uninitialized-variable checks). Re-add if enabling bignum.
         "js_app_loader.c"
         "js_transfer.c"
         "js_display.c"
         "js_image.c"
         "js_input.c"
         "js_mem.c"
         "js_i2c.c"
         "js_spi.c"
         "js_neopixel.c"
         "js_imu.c"
         "js_mag.c"
         "js_audio.c"
         "js_power.c"
         "js_time.c"
         "js_wifi.c"
         "js_csi.c"
         "js_net.c"
         "js_ble.c"
         # Dec 12 feature batch
         "js_watchdog.c"
         "js_settings.c"
         "js_logbuf.c"
         "js_temp.c"
         "js_mdns.c"
         "js_ota.c"
         "js_fs.c"
         "js_sd.c"
         "js_mqtt.c"
         "js_crypto.c"
         "js_repl.c"
         "js_native.c"
         "js_timer.c"
         "js_service.c"
    INCLUDE_DIRS "." "${CMAKE_CURRENT_SOURCE_DIR}" ".."
    REQUIRES esp_timer esp_lcd driver fatfs wear_levelling nvs_flash esp_wifi esp_netif esp_event esp_http_server
             heap esp_psram lwip json
             esp_driver_i2c esp_driver_spi esp_driver_rmt esp_driver_dac esp_adc bt
             mqtt app_update partition_table esp_http_client esp-tls mbedtls
             esp_driver_tsens esp_driver_sdspi sdmmc espressif__elf_loader
)

# ---- Separate FAT+WL storage image (apps only, no firmware embedding) -----
# Stages main.js at /storage/main.js and all other apps/*.js under
# /storage/apps/, then generates build/storage.bin via IDF's wl_fatfsgen.py.
set(STORAGE_STAGE_DIR ${CMAKE_BINARY_DIR}/storage_root)
add_custom_target(storage_stage ALL
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${STORAGE_STAGE_DIR}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STORAGE_STAGE_DIR}/apps
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STORAGE_STAGE_DIR}/lib
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STORAGE_STAGE_DIR}/services
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/../apps ${STORAGE_STAGE_DIR}/apps
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/../lib ${STORAGE_STAGE_DIR}/lib
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/../services ${STORAGE_STAGE_DIR}/services
    COMMAND ${CMAKE_COMMAND} -E rename
            ${STORAGE_STAGE_DIR}/apps/main.js ${STORAGE_STAGE_DIR}/main.js
    VERBATIM
    COMMENT "Staging FAT storage image contents (main.js + apps/ + lib/)"
)
fatfs_create_spiflash_image(storage ${STORAGE_STAGE_DIR})
add_dependencies(fatfs_storage_bin storage_stage)

target_compile_definitions(${COMPONENT_LIB} PRIVATE CONFIG_MALLOC_USABLE_SIZE=0)

# QuickJS needs math library
target_link_libraries(${COMPONENT_TARGET} INTERFACE "-lm")

# Exclude libc-dependent module (not needed on ESP32 — we use LittleFS)
set_source_files_properties(quickjs-libc.c PROPERTIES EXCLUDE_FROM_ALL TRUE)

# Disable -Werror for QuickJS source files (format specifier warnings on Xtensa)
set_source_files_properties(
    quickjs.c cutils.c libregexp.c libunicode.c libbf.c
    PROPERTIES COMPILE_OPTIONS "-Wno-error=all;-Wno-error=format=;-Wno-format;-Wno-error=return-type;-Wno-error=implicit-fallthrough;-Wno-error=incompatible-pointer-types;-Wno-error=cast-function-type;-Wno-error=unused-but-set-variable")

# The vendored QuickJS sources are not compatible with ESP-IDF's global -Werror=all.
target_compile_options(${COMPONENT_LIB} PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wno-error;-include${CMAKE_CURRENT_SOURCE_DIR}/compat.h>)

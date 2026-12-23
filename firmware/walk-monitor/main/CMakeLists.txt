idf_component_register(SRCS "app_main.c" "settings.c" "wifi.c" "outputs.c" "monitor.c" "web.c"
                            "json.c" "camera.c" "photos.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES walk_core photo_store esp_wifi esp_netif esp_event nvs_flash esp_http_server
                                     esp_driver_gpio esp_driver_i2c esp_partition esp_timer lwip
                       EMBED_TXTFILES "index.html")
# The OV7725 answers the camera driver's repeated-start reads with wrong data and no error,
# so replace that one function with a stop/start read (see __wrap_SCCB_Read in camera.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=SCCB_Read")

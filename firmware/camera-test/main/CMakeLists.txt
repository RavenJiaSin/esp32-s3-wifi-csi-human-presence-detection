idf_component_register(SRCS "camera_test.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_driver_gpio esp_driver_ledc esp_driver_i2c esp_timer)
# The OV7725 answers the driver's repeated-start reads with wrong data and no error,
# so replace that one function with a stop/start read (see __wrap_SCCB_Read).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=SCCB_Read")

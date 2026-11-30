idf_component_register(
    SRCS "main.c" "p4_rev1_ledc.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_ledc esp_driver_gpio esp_driver_i2c esp_timer)
# P4 rev<3 LEDC workaround (backlight as plain GPIO), copied from PAPP (see p4_rev1_ledc.c)
foreach(fn ledc_timer_config ledc_channel_config ledc_set_duty ledc_update_duty)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${fn}" "-Wl,-u,__wrap_${fn}")
endforeach()

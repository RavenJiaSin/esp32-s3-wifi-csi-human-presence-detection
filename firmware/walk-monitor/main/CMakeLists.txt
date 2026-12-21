idf_component_register(SRCS "app_main.c" "settings.c" "wifi.c" "outputs.c" "monitor.c" "web.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES walk_core esp_wifi esp_netif esp_event nvs_flash esp_http_server
                                     esp_driver_gpio esp_timer lwip
                       EMBED_TXTFILES "index.html")

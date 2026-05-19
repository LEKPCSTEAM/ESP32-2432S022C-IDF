set(SOURCES
        main.cpp
        CST820.cpp
    )
idf_component_register(SRCS ${SOURCES}
                    INCLUDE_DIRS .
                    REQUIRES nvs_flash esp_wifi esp_event esp_netif esp_http_client esp-tls json driver
                    )

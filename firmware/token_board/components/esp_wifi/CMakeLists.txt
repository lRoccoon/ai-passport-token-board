# IDF 6.1.1 bt and esp_phy require esp_wifi on C3. Export only the
# SDK headers, without the Wi-Fi Kconfig, driver, remote shim or blobs.
idf_component_register(INCLUDE_DIRS "$ENV{IDF_PATH}/components/esp_wifi/include"
                       REQUIRES esp_event esp_phy esp_netif)

# L'hardware della M5Stack Capsule v1.1: è l'unico componente da riscrivere per un'altra scheda.
idf_component_register(
    SRCS
        "src/indicators.cpp"
        "src/power.cpp"
        "src/rtc.cpp"
        "src/sensors.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio
    PRIV_REQUIRES
        esp_adc
        esp_driver_i2c
        esp_driver_i2s
        esp_driver_ledc
        esp_driver_rmt
        esp_driver_sdspi
        esp_driver_spi
        esp_driver_usb_serial_jtag
        fatfs
        sdmmc
        wear_levelling
        qk_core)

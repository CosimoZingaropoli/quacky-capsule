# cJSON 1.7.19 (MIT), copiato da https://github.com/DaveGamble/cJSON senza modifiche.
# ESP-IDF 6 non lo include più tra i componenti: tenerlo qui fissa la versione e lo rende
# disponibile anche alle prove sul PC.
idf_component_register(SRCS "cJSON.c" INCLUDE_DIRS ".")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-float-conversion)

idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "." "../lib")
target_compile_definitions(${COMPONENT_LIB} PRIVATE MAX_NEARBY=1024 SD_MAX_STARS_INT=512)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-unused-function -Wno-unused-variable -Wno-unused-result)

# opusfile 0.12 (xiph.org, BSD), unmodified, without the http/wincerts parts
idf_component_register(
    SRCS "src/info.c" "src/internal.c" "src/opusfile.c" "src/stream.c"
    INCLUDE_DIRS "include"
    REQUIRES ogg 78__esp-opus)
target_compile_definitions(${COMPONENT_LIB} PRIVATE OP_FIXED_POINT)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-all -Wno-extra)

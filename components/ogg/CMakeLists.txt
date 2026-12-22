# libogg 1.3.5 (xiph.org, BSD), unmodified; config_types.h written by hand
idf_component_register(SRCS "src/bitwise.c" "src/framing.c" INCLUDE_DIRS "include")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-all -Wno-extra)

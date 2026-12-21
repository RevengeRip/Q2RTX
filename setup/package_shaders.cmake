# Shaders are compiled into the build tree; SHADER_BUILD_DIR is provided by the
# install script that invokes this (see src/CMakeLists.txt).
SET(SHADER_SOURCES
    ${SHADER_BUILD_DIR}
)
set(out_file "${SOURCE}/baseq2/shaders.pkz")
exec_program(7za ARGS "a -tzip" ${out_file} ${SHADER_SOURCES})

cmake_minimum_required(VERSION 3.20)
project(AgenticOSVenus C)
set(S "${VIRGL}/src")
find_package(Python3 COMPONENTS Interpreter REQUIRED)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${S}/venus/vkr_device_object.py"
    -o "${CMAKE_CURRENT_BINARY_DIR}" "${S}/venus/vkr_device_object.json"
    COMMAND_ERROR_IS_FATAL ANY)
set(VIRGL_MAJOR_VERSION 1)
set(VIRGL_MINOR_VERSION 3)
set(VIRGL_MICRO_VERSION 0)
configure_file("${S}/virgl-version.h.meson" virgl-version.h @ONLY)
file(GLOB VENUS CONFIGURE_DEPENDS "${S}/venus/*.c")
add_library(Venus SHARED venus_host.c ${VENUS} "${S}/virgl_util.c" "${S}/virgl_context.c"
    "${S}/virgl_resource.c" "${S}/gallium/auxiliary/util/u_hash_table.c"
    "${S}/mesa/util/hash_table.c" "${S}/mesa/util/ralloc.c" "${S}/mesa/util/anon_file.c"
    "${S}/mesa/util/os_file.c" "${S}/mesa/util/u_debug.c" "${S}/mesa/util/os_misc.c")
target_include_directories(Venus PRIVATE . "${CMAKE_CURRENT_BINARY_DIR}" "${S}" "${S}/venus"
    "${S}/mesa" "${S}/mesa/compat" "${S}/mesa/pipe" "${S}/mesa/util"
    "${S}/gallium/include" "${S}/gallium/auxiliary" "${S}/drm/drm-uapi")
target_compile_options(Venus PRIVATE -include config.h)
target_link_libraries(Venus PRIVATE "${MOLTENVK}")
set_target_properties(Venus PROPERTIES FRAMEWORK TRUE FRAMEWORK_VERSION A
    MACOSX_FRAMEWORK_IDENTIFIER "dev.agenticos.venus" VERSION 1.0 SOVERSION 1
    XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED NO)

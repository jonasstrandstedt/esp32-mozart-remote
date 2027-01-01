cmake_minimum_required(VERSION 3.16)
project(esp32-mozart-remote-preview C)
set(CMAKE_BUILD_TYPE Release)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(LVGL_DIR ${ROOT}/managed_components/lvgl__lvgl CACHE PATH "LVGL source")
set(CJSON_DIR $ENV{IDF_PATH}/components/json/cJSON CACHE PATH "cJSON source")
file(GLOB_RECURSE LVGL_SRC ${LVGL_DIR}/src/*.c)
add_executable(preview main.c ${ROOT}/main/ui.c ${ROOT}/main/player.c ${ROOT}/main/picture.c ${CJSON_DIR}/cJSON.c
    ${ROOT}/main/fonts/font_text_14.c ${ROOT}/main/fonts/font_text_18.c ${ROOT}/main/fonts/font_text_22.c
    ${ROOT}/main/fonts/font_text_28.c ${ROOT}/main/fonts/font_text_36.c ${ROOT}/main/fonts/font_text_64.c ${ROOT}/main/fonts/font_text_96.c ${LVGL_SRC})
target_include_directories(preview PRIVATE ${ROOT}/main ${LVGL_DIR} ${CJSON_DIR})
target_compile_definitions(preview PRIVATE LV_CONF_SKIP LV_COLOR_DEPTH=16 LV_USE_QRCODE=1
    LV_FONT_MONTSERRAT_20=1 LV_FONT_MONTSERRAT_28=1 LV_FONT_MONTSERRAT_48=1 LV_MEM_SIZE=1048576)
if(MSVC)
    target_compile_options(preview PRIVATE /utf-8) # the texts have characters such as … and –
else()
    target_link_libraries(preview m)
endif()

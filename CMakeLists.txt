cmake_minimum_required(VERSION 3.20)
project(rufus2 VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(RUFUS_BUILD_TUI "Compilar interfaz TUI FTXUI si esta disponible" ON)
option(RUFUS_FETCH_FTXUI "Descargar FTXUI con FetchContent si no esta instalada" OFF)
option(RUFUS_BUILD_TESTS "Compilar pruebas unitarias" ON)

add_compile_options(
    -Wall
    -Wextra
    -Wpedantic
    -Werror
)

# ------------------------------------------------------------------------------
# Biblioteca del nucleo (sin dependencia de TUI)
# ------------------------------------------------------------------------------
add_library(rufus_core STATIC
    src/core/tipos.cpp
    src/core/gestor_dispositivos.cpp
    src/core/inspector_imagenes.cpp
    src/core/escritor_bruto.cpp
    src/core/particionador.cpp
    src/core/formateador.cpp
    src/core/extractor_iso.cpp
    src/core/cargador_arranque.cpp
    src/core/verificador_iso.cpp
    src/core/ejecutor_tareas.cpp
    src/core/validador.cpp
)

target_include_directories(rufus_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

find_package(Threads REQUIRED)
target_link_libraries(rufus_core PUBLIC Threads::Threads)

# ------------------------------------------------------------------------------
# Sondas CLI de diagnostico (solo lectura)
# ------------------------------------------------------------------------------
add_executable(rufus_sonda_dispositivos
    src/tools/sonda_dispositivos.cpp
)
target_link_libraries(rufus_sonda_dispositivos PRIVATE rufus_core)

add_executable(rufus_sonda_imagenes
    src/tools/sonda_imagenes.cpp
)
target_link_libraries(rufus_sonda_imagenes PRIVATE rufus_core)

# ------------------------------------------------------------------------------
# Aplicacion TUI principal (FTXUI)
# ------------------------------------------------------------------------------
if(RUFUS_BUILD_TUI)
    find_package(ftxui QUIET)
    if(NOT ftxui_FOUND AND RUFUS_FETCH_FTXUI)
        include(FetchContent)
        FetchContent_Declare(ftxui
            GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI
            GIT_TAG v5.0.0
        )
        FetchContent_MakeAvailable(ftxui)
        set(ftxui_FOUND TRUE)
    endif()

    if(ftxui_FOUND)
        message(STATUS "FTXUI encontrada — objetivo TUI rufus2 habilitado.")
        add_library(rufus_ui_b STATIC
            src/ui/explorador_archivos.cpp
            src/ui/modal_confirmacion.cpp
            src/ui/vista_resultado.cpp
        )
        target_include_directories(rufus_ui_b PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_link_libraries(rufus_ui_b PUBLIC rufus_core ftxui::screen ftxui::dom ftxui::component)

        add_executable(rufus2
            src/main.cpp
            src/ui/vista_principal.cpp
            src/ui/vista_progreso.cpp
        )
        target_link_libraries(rufus2 PRIVATE rufus_core rufus_ui_b ftxui::screen ftxui::dom ftxui::component)
    else()
        message(STATUS "FTXUI no instalada aun — compilando nucleo, sondas y pruebas. "
                       "Instale con: sudo apt install -y libftxui-dev")
    endif()
endif()

# ------------------------------------------------------------------------------
# Pruebas unitarias (CTest)
# ------------------------------------------------------------------------------
if(RUFUS_BUILD_TESTS)
    enable_testing()

    add_executable(prueba_gestor_dispositivos tests/prueba_gestor_dispositivos.cpp)
    target_link_libraries(prueba_gestor_dispositivos PRIVATE rufus_core)
    add_test(NAME gestor_dispositivos COMMAND prueba_gestor_dispositivos)

    add_executable(prueba_inspector_imagenes tests/prueba_inspector_imagenes.cpp)
    target_link_libraries(prueba_inspector_imagenes PRIVATE rufus_core)
    add_test(NAME inspector_imagenes COMMAND prueba_inspector_imagenes)

    add_executable(prueba_escritor_bruto tests/prueba_escritor_bruto.cpp)
    target_link_libraries(prueba_escritor_bruto PRIVATE rufus_core)
    add_test(NAME escritor_bruto COMMAND prueba_escritor_bruto)

    add_executable(prueba_particion_fat32 tests/prueba_particion_fat32.cpp)
    target_link_libraries(prueba_particion_fat32 PRIVATE rufus_core)
    add_test(NAME particion_fat32 COMMAND prueba_particion_fat32)

    add_executable(prueba_validador tests/prueba_validador.cpp)
    target_link_libraries(prueba_validador PRIVATE rufus_core)
    add_test(NAME validador COMMAND prueba_validador)
endif()

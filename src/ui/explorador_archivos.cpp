#include "rufus/ui/explorador_archivos.hpp"
#include "rufus/core/tipos.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <memory>
#include <string>
#include <vector>

namespace rufus::ui {

namespace {

namespace fs = std::filesystem;

struct EntradaExplorador {
    std::string etiqueta;
    fs::path ruta;
    bool es_directorio = false;
};

std::string a_minusculas(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool tiene_extension_imagen(const fs::path& p) {
    const std::string ext = a_minusculas(p.extension().string());
    return ext == ".iso" || ext == ".img" || ext == ".raw";
}

struct EstadoExplorador {
    fs::path directorio_actual;
    std::vector<EntradaExplorador> entradas;
    std::vector<std::string> etiquetas_menu;
    int indice_seleccionado = 0;
    std::string mensaje_error;

    void cargar_directorio(const fs::path& nuevo_dir) {
        std::error_code ec;
        fs::path canon = fs::weakly_canonical(nuevo_dir, ec);
        if (ec || !fs::exists(canon, ec) || !fs::is_directory(canon, ec)) {
            mensaje_error = "No se pudo abrir el directorio: " + nuevo_dir.string();
            return;
        }

        directorio_actual = canon;
        entradas.clear();
        etiquetas_menu.clear();
        mensaje_error.clear();

        // Entrada ".." para subir un nivel si no estamos en "/".
        if (directorio_actual.has_parent_path() &&
            directorio_actual.parent_path() != directorio_actual) {
            entradas.push_back({"[DIR] .. (subir nivel)", directorio_actual.parent_path(), true});
        }

        std::vector<EntradaExplorador> carpetas;
        std::vector<EntradaExplorador> archivos;

        for (const auto& item : fs::directory_iterator(
                 directorio_actual, fs::directory_options::skip_permission_denied, ec)) {
            std::error_code item_ec;
            const std::string nombre = item.path().filename().string();
            if (!nombre.empty() && nombre[0] == '.') {
                continue; // Ocultar archivos ocultos
            }
            if (item.is_directory(item_ec)) {
                carpetas.push_back({"[DIR] " + nombre + "/", item.path(), true});
            } else if (item.is_regular_file(item_ec) && tiene_extension_imagen(item.path())) {
                const uint64_t tam = item.file_size(item_ec);
                const std::string tam_txt = item_ec ? "N/D" : formatear_bytes(tam);
                archivos.push_back({"[IMG] " + nombre + "  (" + tam_txt + ")", item.path(), false});
            }
        }

        auto ordenar_alfabetico = [](const EntradaExplorador& a, const EntradaExplorador& b) {
            return a.etiqueta < b.etiqueta;
        };
        std::sort(carpetas.begin(), carpetas.end(), ordenar_alfabetico);
        std::sort(archivos.begin(), archivos.end(), ordenar_alfabetico);

        for (auto& c : carpetas) entradas.push_back(std::move(c));
        for (auto& a : archivos) entradas.push_back(std::move(a));

        for (const auto& e : entradas) {
            etiquetas_menu.push_back(e.etiqueta);
        }
        indice_seleccionado = 0;
    }
};

} // namespace

ftxui::Component crear_modal_explorador_archivos(
    const std::string& directorio_inicial,
    std::function<void(const std::string& ruta_seleccionada)> al_seleccionar,
    std::function<void()> al_cancelar) {
    using namespace ftxui;

    auto est = std::make_shared<EstadoExplorador>();
    est->cargar_directorio(directorio_inicial.empty() ? fs::current_path()
                                                      : fs::path(directorio_inicial));

    auto activar_actual = [est, al_seleccionar]() {
        if (est->entradas.empty() || est->indice_seleccionado < 0 ||
            static_cast<size_t>(est->indice_seleccionado) >= est->entradas.size()) {
            return;
        }
        const auto& ent = est->entradas[static_cast<size_t>(est->indice_seleccionado)];
        if (ent.es_directorio) {
            est->cargar_directorio(ent.ruta);
        } else if (al_seleccionar) {
            al_seleccionar(ent.ruta.string());
        }
    };

    MenuOption opt_menu;
    opt_menu.on_enter = activar_actual;
    auto menu = Menu(&est->etiquetas_menu, &est->indice_seleccionado, opt_menu);

    auto btn_subir = Button(" Subir (..) ", [est] {
        if (est->directorio_actual.has_parent_path() &&
            est->directorio_actual.parent_path() != est->directorio_actual) {
            est->cargar_directorio(est->directorio_actual.parent_path());
        }
    });
    auto btn_abrir = Button(" Abrir / Seleccionar ", activar_actual);
    auto btn_cancelar = Button(" Cancelar ", [al_cancelar] {
        if (al_cancelar) {
            al_cancelar();
        }
    });

    auto contenedor = Container::Vertical({
        menu,
        Container::Horizontal({btn_subir, btn_abrir, btn_cancelar}),
    });

    auto vista = Renderer(contenedor, [=] {
        Element lista_el = est->etiquetas_menu.empty()
                               ? text(" (No hay carpetas ni imagenes .iso/.img/.raw aqui)") | dim
                               : (menu->Render() | vscroll_indicator | frame |
                                  size(HEIGHT, EQUAL, 14));

        Elements cuerpo = {
            text(" EXPLORADOR DE IMAGENES (.iso, .img, .raw) ") | bold | inverted | color(Color::Cyan),
            separator(),
            hbox({text("Directorio: ") | bold, text(est->directorio_actual.string()) | color(Color::Yellow)}),
            separator(),
            lista_el,
        };

        if (!est->mensaje_error.empty()) {
            cuerpo.push_back(text(est->mensaje_error) | color(Color::Red));
        }

        cuerpo.push_back(separator());
        cuerpo.push_back(hbox({
            btn_subir->Render(),
            text(" "),
            btn_abrir->Render() | color(Color::Green),
            filler(),
            btn_cancelar->Render(),
        }));
        cuerpo.push_back(text(" Enter: entrar en carpeta o elegir imagen | Esc: cancelar") | dim);

        return vbox(std::move(cuerpo)) | border | size(WIDTH, EQUAL, 76);
    });

    return CatchEvent(vista, [al_cancelar](Event e) {
        if (e == Event::Escape) {
            if (al_cancelar) {
                al_cancelar();
            }
            return true;
        }
        return false;
    });
}

} // namespace rufus::ui

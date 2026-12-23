#ifndef TRAMA_HYPRLAND_H
#define TRAMA_HYPRLAND_H

// Widgets en Hyprland con una ventana normal (trama.window con widget):
// mientras no haya backend de layer-shell (docs/implementation/
// widgets-wayland.md), Trama pide a Hyprland, por su socket, que trate su
// ventana como un widget: flotante, en todos los escritorios, sin borde ni
// foco, con su tamaño y anclada a una esquina de la pantalla.
//
// Dos pasos:
//   1. Antes de crear la ventana, reglas para su clase (sin borde, sin foco,
//      flotante...). La sintaxis cambia entre versiones de Hyprland: se
//      prueba la de Lua (0.55+: eval hl.window_rule, también con tamaño y
//      posición), la de 0.53-0.54 (windowrule ... match:class) y las de
//      antes (windowrulev2, windowrule); vale la primera que acepte.
//   2. Cuando la ventana aparece (se busca por el PID en j/clients):
//      flotante, tamaño, posición y fijada en todos los escritorios, con
//      los dispatchers de Lua (hl.dsp.window.*) o, si no los acepta, con
//      los de antes (setfloating, resizewindowpixel, movewindowpixel, pin).

#include <stdbool.h>
#include <stddef.h>

enum {
    TRAMA_ANCHOR_TOP = 1,
    TRAMA_ANCHOR_BOTTOM = 2,
    TRAMA_ANCHOR_LEFT = 4,
    TRAMA_ANCHOR_RIGHT = 8
};

typedef struct {
    bool found;
    char address[32];   // "0x5612..."
    int monitor;        // id del monitor (-1 si no lo dice)
    bool pinned;        // ya está en todos los escritorios (dispatch pin alterna)
} TramaHyprClient;

typedef struct {
    bool found;
    int id;
    int x, y;           // posición en el escritorio (coordenadas lógicas)
    int width, height;  // en píxeles reales (ver trama_hypr_place)
    float scale;
    int transform;      // 1, 3, 5, 7: girado 90°/270° (ancho y alto se cambian)
    int reserved[4];    // espacio de barras: izquierda, arriba, derecha, abajo
    bool focused;
} TramaHyprMonitor;

// "top right", "bottom", "left"... (palabras separadas por espacios). false
// si hay una palabra que no es top, bottom, left, right ni center.
bool trama_hypr_parse_anchor(const char *text, unsigned *anchor);

// Lectores de las respuestas JSON de Hyprland (j/clients, j/monitors).
// `json` no tiene que acabar en '\0': se lee como mucho `length` bytes.
bool trama_hypr_find_client(const char *json, size_t length, long pid, TramaHyprClient *client);
// El monitor `id`; con id < 0 (o si no está), el que tiene el foco.
bool trama_hypr_find_monitor(const char *json, size_t length, int id, TramaHyprMonitor *monitor);

// Dónde va una ventana de width × height (lógicos) anclada en el monitor,
// a `margin` de los bordes y fuera del espacio reservado. Sin ancla
// horizontal (o vertical) se centra en ese eje.
void trama_hypr_place(const TramaHyprMonitor *monitor, unsigned anchor, int margin,
                      int width, int height, int *x, int *y);

typedef struct {
    bool active;        // hay Hyprland y se pidió widget
    bool placed;        // ya se colocó la ventana
    int attempts;       // frames buscando la ventana
    unsigned anchor;
    int margin;
} TramaHyprWidget;

// ¿Corre Hyprland? (HYPRLAND_INSTANCE_SIGNATURE y su socket).
bool trama_hypr_available(void);

// Paso 1: reglas para la clase, antes de crear la ventana (width × height:
// el tamaño que tendrá; 0 si no se sabe). Sin Hyprland, avisa una vez y deja
// widget->active en false (la ventana es normal). `blur`: que Hyprland
// desenfoque lo de detrás (una ventana transparente).
void trama_hypr_widget_begin(TramaHyprWidget *widget, const char *window_class,
                             unsigned anchor, int margin, int width, int height, bool blur);

// Paso 2: llamar en cada frame hasta que devuelva true (colocada o se
// rindió tras unos segundos sin encontrarla).
bool trama_hypr_widget_frame(TramaHyprWidget *widget, int width, int height);

#endif

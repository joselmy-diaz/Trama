// Lo que puede medir menos que su contenido: un <scroll>, un campo y min-w-0 o
// min-h-0. Y lo que no. Los mismos casos y tamaños que en el navegador:
// KintsugiWed/trama/tests/dom/layout.pz.
#include "ui_case.h"

#define LINES "<column h-auto w-full><rect width=\"20\" height=\"2900\"/></column>"

int main(void) {
    assert(trama_theme_load(NULL, error, sizeof error));

    open_case("<ui flex-row><column w-60><text>side</text></column><scroll id=\"s\" w-full h-full>" LINES "</scroll></ui>");
    same("row: scroll height", box("s").height, 600);
    close_case();

    open_case("<ui><row id=\"r\" h-auto w-full><column w-10 height=\"50\"/><column id=\"s\" w-full h-full>"
              "<rect width=\"20\" height=\"200\"/></column></row></ui>");
    same("auto: row height", box("r").height, 200);
    close_case();

    // Sin min-w-0, nada baja de lo que tiene dentro.
    open_case("<ui><row id=\"r\" w-full><column id=\"a\" w-full><text>some</text></column>"
              "<column id=\"b\" w-full><rect width=\"700\" height=\"50\"/></column></row></ui>");
    same("wide: a", box("a").width, 100);
    same("wide: b", box("b").width, 700);
    close_case();

    open_case("<ui><row id=\"r\" w-full><column id=\"a\" w-full><text>some</text></column>"
              "<column w-full min-w-0><column id=\"b\" w-full min-w-0><rect width=\"700\" height=\"50\"/></column></column>"
              "</row></ui>");
    same("min-w-0: a", box("a").width, 400);
    same("min-w-0: b", box("b").width, 400);
    close_case();

    open_case("<ui><column id=\"a\" w-full h-full min-h-0>" LINES "</column><text id=\"b\" height=\"30\">bottom</text></ui>");
    same("min-h-0: a", box("a").height, 570);
    same("min-h-0: b", box("b").height, 30);
    close_case();

    // Lo que no es un contenedor también.
    open_case("<ui><context t=\"0123456789012345678901234567890123456789012345678901234567890123456789\"/>"
              "<row w-full><text id=\"a\" w-full min-w-0 bind=\"t\"/><column id=\"b\" w-full/></row></ui>");
    same("text: a", box("a").width, 400);
    same("text: b", box("b").width, 400);
    close_case();

    // Dentro de algo que se ajusta a lo de dentro, sigue contando: no se queda en nada.
    open_case("<ui><column id=\"r\" w-auto h-auto><column id=\"a\" w-full min-w-0 h-full min-h-0>"
              "<rect width=\"300\" height=\"50\"/></column></column></ui>");
    same("auto: width", box("a").width, 300);
    same("auto: height", box("a").height, 50);
    close_case();

    open_case("<ui><context t=\"\"/><row width=\"448\" gap-4>"
              "<column id=\"a\" w-full><input id=\"x\" w-full bind=\"t\"/></column>"
              "<column id=\"b\" w-full><row w-full><input id=\"y\" w-full bind=\"t\"/></row><textarea w-full bind=\"t\"/></column>"
              "</row></ui>");
    same("fields: a", box("a").width, 216);
    same("fields: b", box("b").width, 216);
    same("fields: x", box("x").width, 216);
    same("fields: y", box("y").width, 216);
    close_case();

    if (failures) return 1;
    puts("shrink tests passed");
    return 0;
}

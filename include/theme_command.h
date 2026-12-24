#ifndef TRAMA_THEME_COMMAND_H
#define TRAMA_THEME_COMMAND_H

/**
 * La orden `theme [set|unset|reset|path|list]`: el tema del usuario
 * (~/.config/trama/theme.conf). `program` es el nombre que sale en la ayuda
 * ("trama", "kintsugictl"); argv[1] es "theme". Devuelve el código de salida.
 */
int trama_theme_command(const char *program, int argc, const char *argv[]);

#endif

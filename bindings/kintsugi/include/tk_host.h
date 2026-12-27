#ifndef TK_HOST_H
#define TK_HOST_H

/** Lo que vm.run pide para la ventana del programa que lanza (sin pantalla, una
 *  captura): KINTSUGI_RUN_WINDOW y KINTSUGI_RUN_CAPTURE pasan a ser las
 *  variables de Trama, una vez. */
void tk_host_run_environment(void);

#endif

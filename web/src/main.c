// trama-web: sirve un documento .trama en el navegador.

#include "theme.h"
#include "trama_web.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t stop_requested = 0;

static void handle_signal(int signal_number) {
    (void)signal_number;
    stop_requested = 1;
}

static void usage(FILE *out) {
    fputs(
        "Usage: trama-web [options] DOCUMENT.trama\n"
        "\n"
        "Serves a Trama document as a web page. Each visitor gets their own state;\n"
        "events run on the server and the page updates in place.\n"
        "\n"
        "Options:\n"
        "  --host ADDRESS       address to listen on (default 127.0.0.1;\n"
        "                       use 0.0.0.0 to accept other machines)\n"
        "  --port N             port (default 8080; 0 picks a free one)\n"
        "  --theme FILE         Trama theme file (theme.conf)\n"
        "  --max-sessions N     visitors kept in memory (default 200)\n"
        "  --idle-timeout SEC   forget a visitor after SEC idle seconds (default 1800)\n"
        "  --check              validate the document and exit\n"
        "  -q, --quiet          do not log requests\n"
        "  -h, --help           show this help\n",
        out
    );
}

static bool parse_unsigned(const char *text, unsigned long max, unsigned long *value) {
    char *end = NULL;
    unsigned long parsed = strtoul(text ? text : "", &end, 10);
    if (!text || end == text || *end != '\0' || parsed > max) {
        return false;
    }
    *value = parsed;
    return true;
}

int main(int argc, char **argv) {
    const char *document = NULL;
    const char *host = "127.0.0.1";
    const char *theme = NULL;
    unsigned long port = 8080;
    unsigned long max_sessions = 0;
    unsigned long idle_timeout = 0;
    bool check_only = false;
    bool quiet = false;

    for (int i = 1; i < argc; i++) {
        const char *argument = argv[i];
        const char *next = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(argument, "-h") == 0 || strcmp(argument, "--help") == 0) {
            usage(stdout);
            return 0;
        } else if (strcmp(argument, "--host") == 0 && next) {
            host = next;
            i++;
        } else if (strcmp(argument, "--port") == 0) {
            if (!parse_unsigned(next, 65535, &port)) {
                fprintf(stderr, "❌ --port needs a number from 0 to 65535\n");
                return 2;
            }
            i++;
        } else if ((strcmp(argument, "--theme") == 0 || strcmp(argument, "--tema") == 0) && next) {
            theme = next;
            i++;
        } else if (strcmp(argument, "--max-sessions") == 0) {
            if (!parse_unsigned(next, 100000, &max_sessions) || max_sessions == 0) {
                fprintf(stderr, "❌ --max-sessions needs a number from 1 to 100000\n");
                return 2;
            }
            i++;
        } else if (strcmp(argument, "--idle-timeout") == 0) {
            if (!parse_unsigned(next, 7 * 24 * 3600, &idle_timeout) || idle_timeout == 0) {
                fprintf(stderr, "❌ --idle-timeout needs a number of seconds\n");
                return 2;
            }
            i++;
        } else if (strcmp(argument, "--check") == 0) {
            check_only = true;
        } else if (strcmp(argument, "-q") == 0 || strcmp(argument, "--quiet") == 0) {
            quiet = true;
        } else if (argument[0] == '-') {
            fprintf(stderr, "❌ Unknown option: %s\n\n", argument);
            usage(stderr);
            return 2;
        } else if (!document) {
            document = argument;
        } else {
            fprintf(stderr, "❌ Only one document can be served\n");
            return 2;
        }
    }
    if (!document) {
        usage(stderr);
        return 2;
    }

    char error[512] = { 0 };
    if (!trama_theme_load(theme, error, sizeof(error))) {
        fprintf(stderr, "❌ %s\n", error);
        return 1;
    }
    TramaWebAppOptions app_options = {
        .max_sessions = (size_t)max_sessions,
        .idle_timeout_seconds = (unsigned)idle_timeout
    };
    TramaWebApp *app = trama_web_app_create(document, &app_options, error, sizeof(error));
    if (!app) {
        fprintf(stderr, "❌ %s\n", error);
        return 1;
    }
    if (check_only) {
        printf("Valid document: %s\n", document);
        trama_web_app_destroy(app);
        return 0;
    }

    TramaWebServerOptions server_options = {
        .host = host,
        .port = (uint16_t)port,
        .log_requests = !quiet
    };
    TramaWebServer *server = trama_web_server_start(app, &server_options, error, sizeof(error));
    if (!server) {
        fprintf(stderr, "❌ %s\n", error);
        trama_web_app_destroy(app);
        return 1;
    }

    struct sigaction action = { 0 };
    action.sa_handler = handle_signal;
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    signal(SIGPIPE, SIG_IGN);

    bool any_address = strcmp(host, "0.0.0.0") == 0 || strcmp(host, "::") == 0;
    printf("Trama web server: http://%s:%u/  (Ctrl+C to stop)\n",
           any_address ? "localhost" : host, (unsigned)trama_web_server_port(server));
    fflush(stdout);
    while (!stop_requested) {
        pause();
    }
    printf("\nStopping...\n");
    trama_web_server_stop(server);
    trama_web_app_destroy(app);
    return 0;
}

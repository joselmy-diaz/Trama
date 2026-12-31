#include "actions.h"

#include "animation.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Qué se hace con unas acciones. CHECK (al cargar) las evalúa con los valores
// iniciales, sin efectos. SKIP, la rama que no toca de un `if`: solo se mira
// que esté bien escrita y que sus variables existan, porque sus cuentas pueden
// no valer (if (n != 0) { set x = 10 / n }).
typedef enum { ACTION_RUN, ACTION_CHECK, ACTION_SKIP } ActionMode;

typedef struct {
    const char *cursor;
    unsigned depth;      // paréntesis abiertos en la expresión
    ActionMode mode;
    TramaContext *context;
    char *error;
    size_t error_size;
} ActionParser;

// Deja el motivo en el error. Siempre false, para devolverlo.
__attribute__((format(printf, 2, 3)))
static bool fail(ActionParser *parser, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(parser->error, parser->error_size, format, arguments);
    va_end(arguments);
    return false;
}

static void skip_space(const char **cursor) {
    while (isspace((unsigned char)**cursor)) {
        (*cursor)++;
    }
}

static bool is_identifier_start(char c) {
    return isalpha((unsigned char)c) || c == '_';
}

static bool is_identifier_char(char c) {
    return isalnum((unsigned char)c) || c == '_';
}

static bool is_valid_identifier(const char *identifier) {
    if (!identifier || !is_identifier_start(identifier[0])) {
        return false;
    }
    for (size_t i = 1; identifier[i]; i++) {
        if (!is_identifier_char(identifier[i])) {
            return false;
        }
    }
    return true;
}

static bool read_identifier(const char **cursor, char *identifier, size_t capacity) {
    skip_space(cursor);
    if (!capacity || !is_identifier_start(**cursor)) {
        return false;
    }
    size_t length = 0;
    while (is_identifier_char(**cursor)) {
        if (length + 1 >= capacity) {
            return false;
        }
        identifier[length++] = *(*cursor)++;
    }
    identifier[length] = '\0';
    return true;
}

const char *trama_context_get(const TramaContext *context, const char *name) {
    for (size_t i = 0; i < context->count; i++) {
        if (strcmp(context->variables[i].name, name) == 0) {
            return context->variables[i].value;
        }
    }
    return NULL;
}

bool trama_context_set(
    TramaContext *context,
    const char *name,
    const char *value,
    char *error,
    size_t error_size
) {
    for (size_t i = 0; i < context->count; i++) {
        if (strcmp(context->variables[i].name, name) == 0) {
            if (strlen(value) >= sizeof(context->variables[i].value)) {
                snprintf(error, error_size, "value too long for '%s'", name);
                return false;
            }
            snprintf(context->variables[i].value, sizeof(context->variables[i].value), "%s", value);
            return true;
        }
    }
    snprintf(error, error_size, "variable not declared: '%s'", name);
    return false;
}

bool trama_context_initialize(
    TramaContext *context,
    const MarkupNode *root,
    char *error,
    size_t error_size
) {
    memset(context, 0, sizeof(*context));
    const MarkupNode *context_node = NULL;
    for (const MarkupNode *node = root->children; node; node = node->next) {
        if (node->type == MARKUP_NODE_ELEMENT && strcmp(node->name, "context") == 0) {
            if (context_node) {
                snprintf(error, error_size, "only one <context> is allowed");
                return false;
            }
            context_node = node;
        }
    }
    if (!context_node) {
        return true;
    }
    if (context_node->attribute_count > TRAMA_CONTEXT_MAX_VARIABLES) {
        snprintf(error, error_size, "too many variables in <context>");
        return false;
    }
    for (size_t i = 0; i < context_node->attribute_count; i++) {
        const char *name = context_node->attributes[i].name;
        const char *value = context_node->attributes[i].value;
        if (!is_valid_identifier(name)) {
            snprintf(error, error_size, "invalid variable name: '%s'", name);
            return false;
        }
        if (strlen(value) >= TRAMA_CONTEXT_VALUE_LENGTH) {
            snprintf(error, error_size, "initial value too long for '%s'", name);
            return false;
        }
        TramaVariable *variable = &context->variables[context->count++];
        snprintf(variable->name, sizeof(variable->name), "%s", name);
        /* La longitud ya se valido arriba: se copia completo, terminador incluido. */
        memcpy(variable->value, value, strlen(value) + 1);
    }
    return true;
}

static bool parse_expression(ActionParser *parser, double *value);

static bool parse_factor(ActionParser *parser, double *value) {
    skip_space(&parser->cursor);
    if (++parser->depth > 32) {
        parser->depth--;
        fail(parser, "expression nested too deeply");
        return false;
    }

    bool success = false;
    if (*parser->cursor == '(') {
        parser->cursor++;
        success = parse_expression(parser, value);
        if (!success) {
            parser->depth--;
            return false;
        }
        skip_space(&parser->cursor);
        if (*parser->cursor != ')') {
            fail(parser, "missing ')' in the expression");
            success = false;
        } else {
            parser->cursor++;
        }
    } else if (*parser->cursor == '+' || *parser->cursor == '-') {
        char sign = *parser->cursor++;
        success = parse_factor(parser, value);
        if (success && sign == '-') {
            *value = -*value;
        }
    } else if (isdigit((unsigned char)*parser->cursor) || *parser->cursor == '.') {
        char *end = NULL;
        *value = strtod(parser->cursor, &end);
        success = end != parser->cursor && isfinite(*value);
        parser->cursor = end;
    } else {
        char name[MARKUP_MAX_NAME_LENGTH];
        if (read_identifier(&parser->cursor, name, sizeof(name))) {
            const char *stored = trama_context_get(parser->context, name);
            char *end = NULL;
            if (stored) {
                *value = strtod(stored, &end);
                success = end != stored && *end == '\0' && isfinite(*value);
                if (!success && strcmp(stored, "true") == 0) {
                    *value = 1.0;
                    success = true;
                } else if (!success && strcmp(stored, "false") == 0) {
                    *value = 0.0;
                    success = true;
                } else if (!success && parser->mode == ACTION_SKIP) {
                    *value = 0.0;
                    success = true;
                }
            } else if (strcmp(name, "true") == 0) {
                *value = 1.0;
                success = true;
            } else if (strcmp(name, "false") == 0) {
                *value = 0.0;
                success = true;
            }
            if (!success) {
                fail(parser, "expected a number in '%s'", name);
            }
        } else {
            fail(parser, "expected a number in the expression");
        }
    }
    parser->depth--;
    return success;
}

static bool parse_term(ActionParser *parser, double *value) {
    if (!parse_factor(parser, value)) {
        return false;
    }
    while (true) {
        skip_space(&parser->cursor);
        char op = *parser->cursor;
        if (op != '*' && op != '/') {
            return true;
        }
        parser->cursor++;
        double rhs;
        if (!parse_factor(parser, &rhs)) {
            return false;
        }
        if (parser->mode == ACTION_SKIP) {
            *value = 0.0;
            continue;
        }
        if (op == '/' && rhs == 0.0) {
            return fail(parser, "division by zero");
        }
        *value = op == '*' ? *value * rhs : *value / rhs;
        if (!isfinite(*value)) {
            return fail(parser, "numeric result out of range");
        }
    }
}

static bool parse_expression(ActionParser *parser, double *value) {
    if (!parse_term(parser, value)) {
        return false;
    }
    while (true) {
        skip_space(&parser->cursor);
        char op = *parser->cursor;
        if (op != '+' && op != '-') {
            return true;
        }
        parser->cursor++;
        double rhs;
        if (!parse_term(parser, &rhs)) {
            return false;
        }
        *value = op == '+' ? *value + rhs : *value - rhs;
        if (parser->mode == ACTION_SKIP) *value = 0.0;
        if (!isfinite(*value)) {
            return fail(parser, "numeric result out of range");
        }
    }
}

static bool parse_condition(ActionParser *parser, bool *result) {
    double left;
    if (!parse_expression(parser, &left)) {
        return false;
    }
    skip_space(&parser->cursor);

    const char *operator = parser->cursor;
    size_t operator_length = 0;
    if (strncmp(operator, "==", 2) == 0 ||
        strncmp(operator, "!=", 2) == 0 ||
        strncmp(operator, "<=", 2) == 0 ||
        strncmp(operator, ">=", 2) == 0) {
        operator_length = 2;
    } else if (*operator == '<' || *operator == '>') {
        operator_length = 1;
    } else {
        *result = left != 0.0;
        return true;
    }

    parser->cursor += operator_length;
    double right;
    if (!parse_expression(parser, &right)) {
        return false;
    }
    if (operator_length == 2 && operator[0] == '=' && operator[1] == '=') {
        *result = left == right;
    } else if (operator_length == 2 && operator[0] == '!' && operator[1] == '=') {
        *result = left != right;
    } else if (*operator == '<') {
        *result = operator_length == 2 ? left <= right : left < right;
    } else {
        *result = operator_length == 2 ? left >= right : left > right;
    }
    return true;
}

static bool parse_string_literal(ActionParser *parser, char *value, size_t capacity) {
    char quote = *parser->cursor++;
    size_t length = 0;
    while (*parser->cursor && *parser->cursor != quote) {
        char c = *parser->cursor++;
        if (c == '\\' && *parser->cursor) {
            c = *parser->cursor++;
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
        }
        if (length + 1 >= capacity) return fail(parser, "text too long");
        value[length++] = c;
    }
    if (*parser->cursor != quote) return fail(parser, "unterminated text literal");
    parser->cursor++;
    value[length] = '\0';
    return true;
}

// Salta los espacios. ¿Empieza aquí un texto entre comillas?
static bool at_string(ActionParser *parser) {
    skip_space(&parser->cursor);
    return *parser->cursor == '"' || *parser->cursor == '\'';
}

// ¿Sigue la palabra `word`? Si es así, la salta.
static bool accept_word(ActionParser *parser, const char *word) {
    size_t length = strlen(word);
    skip_space(&parser->cursor);
    if (strncmp(parser->cursor, word, length) != 0 || is_identifier_char(parser->cursor[length])) return false;
    parser->cursor += length;
    return true;
}

static bool accept_char(ActionParser *parser, char c) {
    skip_space(&parser->cursor);
    if (*parser->cursor != c) return false;
    parser->cursor++;
    return true;
}

static bool read_page_path(ActionParser *parser, char *path, size_t path_size, const char *action) {
    size_t length = 0;
    if (at_string(parser)) {
        if (!parse_string_literal(parser, path, path_size)) return false;
    } else {
        while (*parser->cursor && !isspace((unsigned char)*parser->cursor) &&
               *parser->cursor != ';' && *parser->cursor != '}') {
            if (length + 1 >= path_size) return fail(parser, "path too long after '%s'", action);
            path[length++] = *parser->cursor++;
        }
        path[length] = '\0';
    }
    length = strlen(path);
    if (length < 6 || strcmp(path + length - 6, ".trama") != 0) {
        return fail(parser, "'%s' needs a path ending in .trama", action);
    }
    if (path[0] == '/' || path[0] == '\\' || (isalpha((unsigned char)path[0]) && path[1] == ':')) {
        return fail(parser, "the path of '%s' must be relative", action);
    }
    return true;
}

// El valor de una variable, o NULL (con el motivo) si no existe.
static const char *stored_value(ActionParser *parser, const char *name) {
    const char *value = trama_context_get(parser->context, name);
    if (!value) fail(parser, "variable not declared: '%s'", name);
    return value;
}

// En una rama que no toca, la variable solo tiene que existir.
static bool assign(ActionParser *parser, const char *name, const char *value) {
    if (parser->mode == ACTION_SKIP) return stored_value(parser, name) != NULL;
    return trama_context_set(parser->context, name, value, parser->error, parser->error_size);
}

static bool run_sequence(ActionParser *parser, bool in_block);

// El bloque de un `if` o de su `else`, ya abierto: el que no toca, sin ejecutar.
static bool run_block(ActionParser *parser, bool taken) {
    ActionMode mode = parser->mode;
    if (!taken) parser->mode = ACTION_SKIP;
    bool ok = run_sequence(parser, true);
    parser->mode = mode;
    return ok;
}

static bool run_if(ActionParser *parser) {
    bool condition = false;
    if (!accept_char(parser, '(')) return fail(parser, "expected '(' after 'if'");
    if (!parse_condition(parser, &condition)) return false;
    if (!accept_char(parser, ')')) return fail(parser, "expected ')' in the 'if' condition");
    if (!accept_char(parser, '{')) return fail(parser, "expected '{' after the 'if' condition");
    if (!run_block(parser, condition)) return false;
    if (!accept_word(parser, "else")) return true;
    if (!accept_char(parser, '{')) return fail(parser, "expected '{' after 'else'");
    return run_block(parser, !condition);
}

static bool run_set(ActionParser *parser) {
    char name[MARKUP_MAX_NAME_LENGTH], value[TRAMA_CONTEXT_VALUE_LENGTH];
    if (!read_identifier(&parser->cursor, name, sizeof(name))) {
        return fail(parser, "expected a variable name after 'set'");
    }
    if (!accept_char(parser, '=')) return fail(parser, "expected '=' in the assignment");
    if (at_string(parser)) {
        if (!parse_string_literal(parser, value, sizeof(value))) return false;
    } else if (accept_word(parser, "true")) {
        strcpy(value, "true");
    } else if (accept_word(parser, "false")) {
        strcpy(value, "false");
    } else {
        double number;
        if (!parse_expression(parser, &number)) return false;
        snprintf(value, sizeof(value), "%.15g", number);
    }
    return assign(parser, name, value);
}

// toggle, inc y dec.
static bool run_change(ActionParser *parser, const char *command) {
    char name[MARKUP_MAX_NAME_LENGTH], updated[TRAMA_CONTEXT_VALUE_LENGTH];
    if (!read_identifier(&parser->cursor, name, sizeof(name))) {
        return fail(parser, "expected a variable after '%s'", command);
    }
    const char *current = stored_value(parser, name);
    if (!current) return false;
    if (parser->mode == ACTION_SKIP) return true;
    if (strcmp(command, "toggle") == 0) {
        bool on = strcmp(current, "true") == 0;
        if (!on && strcmp(current, "false") != 0) return fail(parser, "'toggle' needs a boolean variable");
        return assign(parser, name, on ? "false" : "true");
    }
    char *end = NULL;
    double number = strtod(current, &end);
    if (end == current || *end != '\0' || !isfinite(number)) {
        return fail(parser, "'%s' needs a numeric variable", command);
    }
    number += strcmp(command, "inc") == 0 ? 1.0 : -1.0;
    if (!isfinite(number)) return fail(parser, "numeric result out of range");
    snprintf(updated, sizeof(updated), "%.15g", number);
    return assign(parser, name, updated);
}

static bool run_emit(ActionParser *parser) {
    char text[TRAMA_CONTEXT_VALUE_LENGTH], name[MARKUP_MAX_NAME_LENGTH];
    const char *value = text;
    if (at_string(parser)) {
        if (!parse_string_literal(parser, text, sizeof(text))) return false;
    } else if (!read_identifier(&parser->cursor, name, sizeof(name))) {
        return fail(parser, "expected text or a variable after 'emit'");
    } else if (!(value = stored_value(parser, name))) {
        return false;
    }
    if (parser->mode == ACTION_RUN) {
        printf("%s\n", value);
        fflush(stdout);
    }
    return true;
}

// replay id (o "id"): reinicia las animaciones de ese elemento.
static bool run_replay(ActionParser *parser) {
    char id[MARKUP_MAX_VALUE_LENGTH];
    if (at_string(parser)) {
        if (!parse_string_literal(parser, id, sizeof(id))) return false;
    } else {
        size_t length = 0;
        while (is_identifier_char(*parser->cursor) || *parser->cursor == '-') {
            if (length + 1 >= sizeof(id)) return fail(parser, "id too long after 'replay'");
            id[length++] = *parser->cursor++;
        }
        id[length] = '\0';
    }
    if (!id[0]) return fail(parser, "expected an element id after 'replay'");
    if (parser->mode == ACTION_RUN) trama_animation_replay(id);
    return true;
}

static bool run_render(ActionParser *parser) {
    char path[MARKUP_MAX_VALUE_LENGTH];
    if (!read_page_path(parser, path, sizeof(path), "render")) return false;
    if (parser->mode == ACTION_RUN) {
        parser->context->render_requested = true;
        snprintf(parser->context->render_path, sizeof(parser->context->render_path), "%s", path);
    }
    return true;
}

static bool run_navigate(ActionParser *parser) {
    char view_id[MARKUP_MAX_NAME_LENGTH], path[MARKUP_MAX_VALUE_LENGTH];
    if (!read_identifier(&parser->cursor, view_id, sizeof(view_id))) {
        return fail(parser, "expected an <outlet> id after 'navigate'");
    }
    if (!read_page_path(parser, path, sizeof(path), "navigate")) return false;
    if (parser->mode == ACTION_RUN) {
        parser->context->view_requested = true;
        snprintf(parser->context->view_id, sizeof(parser->context->view_id), "%s", view_id);
        snprintf(parser->context->view_path, sizeof(parser->context->view_path), "%s", path);
    }
    return true;
}

static bool run_command(ActionParser *parser, const char *command) {
    if (strcmp(command, "if") == 0) return run_if(parser);
    if (strcmp(command, "set") == 0) return run_set(parser);
    if (strcmp(command, "toggle") == 0 || strcmp(command, "inc") == 0 || strcmp(command, "dec") == 0) {
        return run_change(parser, command);
    }
    if (strcmp(command, "emit") == 0) return run_emit(parser);
    if (strcmp(command, "render") == 0) return run_render(parser);
    if (strcmp(command, "replay") == 0) return run_replay(parser);
    if (strcmp(command, "navigate") == 0) return run_navigate(parser);
    return fail(parser, "unknown action: '%s'", command);
}

// Acciones separadas por ';', hasta el final o hasta el '}' de su bloque.
static bool run_sequence(ActionParser *parser, bool in_block) {
    while (true) {
        char command[16];
        if (in_block && accept_char(parser, '}')) return true;
        skip_space(&parser->cursor);
        if (!*parser->cursor) return !in_block || fail(parser, "missing '}' closing the 'if' block");
        if (*parser->cursor == '}') return fail(parser, "unexpected '}' in the actions");
        if (!read_identifier(&parser->cursor, command, sizeof(command))) return fail(parser, "expected an action");
        if (!run_command(parser, command)) return false;
        if (accept_char(parser, ';')) continue;
        if (*parser->cursor != (in_block ? '}' : '\0')) return fail(parser, "expected ';' between actions");
    }
}

static bool run_actions(TramaContext *context, const char *source, ActionMode mode, char *error, size_t error_size) {
    ActionParser parser = {
        .cursor = source, .mode = mode, .context = context, .error = error, .error_size = error_size
    };
    return run_sequence(&parser, false);
}

bool trama_action_execute(
    TramaContext *context,
    const char *source,
    char *error,
    size_t error_size
) {
    return run_actions(context, source, ACTION_RUN, error, error_size);
}

static bool validate_action_source(
    const MarkupNode *node,
    const TramaContext *context,
    const char *source,
    char *error,
    size_t error_size
) {
    TramaContext test_context = *context;
    if (run_actions(&test_context, source, ACTION_CHECK, error, error_size)) {
        return true;
    }

    char detail[192];
    snprintf(detail, sizeof(detail), "%s", error);
    snprintf(error, error_size, "%s:%u: %s", node->name, node->line, detail);
    return false;
}

static bool validate_node_actions(
    const MarkupNode *node,
    const TramaContext *context,
    char *error,
    size_t error_size
) {
    const char *binding = markup_get_attribute(node, "bind");
    if ((strcmp(node->name, "input") == 0 || strcmp(node->name, "textarea") == 0) && !binding) {
        snprintf(error, error_size, "%s:%u: the 'bind' attribute is required", node->name, node->line);
        return false;
    }
    if (binding && !trama_context_get(context, binding)) {
        snprintf(error, error_size, "%s:%u: variable not declared in bind: '%s'", node->name, node->line, binding);
        return false;
    }
    static const char *const event_attributes[] = {
        "onClick", "onhover", "onwheel", "onmousedown", "onmouseup", "onmousemove",
        "onkeydown", "onkeyup", "onkey", "onresize", "onend", "onChange", "onSubmit", "onClose",
        "onselection", "onselect", "onunselect"
    };
    for (size_t i = 0; i < sizeof(event_attributes) / sizeof(event_attributes[0]); i++) {
        const char *source = markup_get_attribute(node, event_attributes[i]);
        if (source && !validate_action_source(node, context, source, error, error_size)) {
            return false;
        }
    }
    for (const MarkupNode *child = node->children; child; child = child->next) {
        if (child->type == MARKUP_NODE_ELEMENT &&
            strcmp(child->name, "context") != 0 &&
            !validate_node_actions(child, context, error, error_size)) {
            return false;
        }
    }
    return true;
}

bool trama_actions_validate(
    const MarkupNode *root,
    const TramaContext *context,
    char *error,
    size_t error_size
) {
    return validate_node_actions(root, context, error, error_size);
}

static const char *context_scope_get(void *self, const char *name) {
    return trama_context_get(self, name);
}

static bool context_scope_set(
    void *self,
    const char *name,
    const char *value,
    char *error,
    size_t error_size
) {
    return trama_context_set(self, name, value, error, error_size);
}

static bool context_scope_dispatch(
    void *self,
    const MarkupNode *node,
    const char *event_name,
    const char *handler,
    char *error,
    size_t error_size
) {
    (void)node;
    (void)event_name;
    return trama_action_execute(self, handler, error, error_size);
}

void trama_context_bind_scope(TramaContext *context, TramaScope *scope) {
    if (!scope) {
        return;
    }
    scope->values = (TramaValueStore) {
        .self = context,
        .get = context_scope_get,
        .set = context_scope_set
    };
    scope->events = (TramaEventSink) {
        .self = context,
        .dispatch = context_scope_dispatch
    };
}

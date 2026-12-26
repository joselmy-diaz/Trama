#include "actions.h"

#include "animation.h"

#include <ctype.h>
#include <math.h>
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
    unsigned depth;
    bool skip;   // los valores no importan: ACTION_SKIP
    TramaContext *context;
    char *error;
    size_t error_size;
} ExpressionParser;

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
        snprintf(error, error_size, "demasiadas variables en <context>");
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

static bool parse_expression(ExpressionParser *parser, double *value);

static bool parse_factor(ExpressionParser *parser, double *value) {
    skip_space(&parser->cursor);
    if (++parser->depth > 32) {
        parser->depth--;
        snprintf(parser->error, parser->error_size, "expresion demasiado anidada");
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
            snprintf(parser->error, parser->error_size, "missing ')' in the expression");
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
                } else if (!success && parser->skip) {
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
                snprintf(parser->error, parser->error_size, "expected a number in '%s'", name);
            }
        } else {
            snprintf(parser->error, parser->error_size, "expected a number in the expression");
        }
    }
    parser->depth--;
    return success;
}

static bool parse_term(ExpressionParser *parser, double *value) {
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
        if (parser->skip) {
            *value = 0.0;
            continue;
        }
        if (op == '/' && rhs == 0.0) {
            snprintf(parser->error, parser->error_size, "division por cero");
            return false;
        }
        *value = op == '*' ? *value * rhs : *value / rhs;
        if (!isfinite(*value)) {
            snprintf(parser->error, parser->error_size, "numeric result out of range");
            return false;
        }
    }
}

static bool parse_expression(ExpressionParser *parser, double *value) {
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
        if (parser->skip) *value = 0.0;
        if (!isfinite(*value)) {
            snprintf(parser->error, parser->error_size, "numeric result out of range");
            return false;
        }
    }
}

static bool parse_condition(ExpressionParser *parser, bool *result) {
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

static bool parse_string_literal(
    const char **cursor,
    char *value,
    size_t capacity,
    char *error,
    size_t error_size
) {
    char quote = *(*cursor)++;
    size_t length = 0;
    while (**cursor && **cursor != quote) {
        char c = *(*cursor)++;
        if (c == '\\' && **cursor) {
            c = *(*cursor)++;
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
        }
        if (length + 1 >= capacity) {
            snprintf(error, error_size, "literal demasiado largo");
            return false;
        }
        value[length++] = c;
    }
    if (**cursor != quote) {
        snprintf(error, error_size, "unterminated text literal");
        return false;
    }
    (*cursor)++;
    value[length] = '\0';
    return true;
}

static bool read_page_path(
    const char **cursor,
    char *path,
    size_t path_size,
    const char *action,
    char *error,
    size_t error_size
) {
    skip_space(cursor);
    if (**cursor == '"' || **cursor == '\'') {
        if (!parse_string_literal(cursor, path, path_size, error, error_size)) {
            return false;
        }
    } else {
        size_t length = 0;
        while (**cursor && !isspace((unsigned char)**cursor) &&
               **cursor != ';' && **cursor != '}') {
            if (length + 1 >= path_size) {
                snprintf(error, error_size, "path too long after '%s'", action);
                return false;
            }
            path[length++] = *(*cursor)++;
        }
        path[length] = '\0';
    }

    size_t length = strlen(path);
    if (length < 6 || strcmp(path + length - 6, ".trama") != 0) {
        snprintf(error, error_size, "'%s' needs a path ending in .trama", action);
        return false;
    }
    if (path[0] == '/' || path[0] == '\\' ||
        (isalpha((unsigned char)path[0]) && path[1] == ':')) {
        snprintf(error, error_size, "the path of '%s' must be relative", action);
        return false;
    }
    return true;
}

// `set`, `toggle`, `inc` y `dec`: en una rama que no toca, la variable solo tiene que existir.
static bool assign(TramaContext *context, const char *name, const char *value, ActionMode mode,
                   char *error, size_t error_size) {
    if (mode != ACTION_SKIP) return trama_context_set(context, name, value, error, error_size);
    if (trama_context_get(context, name)) return true;
    snprintf(error, error_size, "variable not declared: '%s'", name);
    return false;
}

static bool execute_action_sequence(
    TramaContext *context,
    const char **cursor,
    bool stop_at_brace,
    char *error,
    size_t error_size,
    ActionMode mode
) {
    while (true) {
        skip_space(cursor);
        if (stop_at_brace && **cursor == '}') {
            (*cursor)++;
            return true;
        }
        if (!**cursor) {
            if (stop_at_brace) {
                snprintf(error, error_size, "missing '}' closing the 'if' block");
                return false;
            }
            return true;
        }
        if (**cursor == '}') {
            snprintf(error, error_size, "unexpected '}' in the actions");
            return false;
        }
        char command[16];
        if (!read_identifier(cursor, command, sizeof(command))) {
            snprintf(error, error_size, "expected an action");
            return false;
        }
        if (strcmp(command, "if") == 0) {
            ExpressionParser parser = {
                .cursor = *cursor,
                .skip = mode == ACTION_SKIP,
                .context = context,
                .error = error,
                .error_size = error_size
            };
            skip_space(&parser.cursor);
            if (*parser.cursor++ != '(') {
                snprintf(error, error_size, "expected '(' after 'if'");
                return false;
            }
            bool condition = false;
            if (!parse_condition(&parser, &condition)) {
                return false;
            }
            skip_space(&parser.cursor);
            if (*parser.cursor++ != ')') {
                snprintf(error, error_size, "expected ')' in the 'if' condition");
                return false;
            }
            skip_space(&parser.cursor);
            if (*parser.cursor++ != '{') {
                snprintf(error, error_size, "expected '{' after the 'if' condition");
                return false;
            }
            *cursor = parser.cursor;

            if (!execute_action_sequence(
                    context,
                    cursor,
                    true,
                    error,
                    error_size,
                    condition ? mode : ACTION_SKIP)) {
                return false;
            }

            skip_space(cursor);
            bool has_else = strncmp(*cursor, "else", 4) == 0 &&
                !is_identifier_char((*cursor)[4]);
            if (has_else) {
                *cursor += 4;
                skip_space(cursor);
                if (*(*cursor)++ != '{') {
                    snprintf(error, error_size, "expected '{' after 'else'");
                    return false;
                }
                if (!execute_action_sequence(
                        context,
                        cursor,
                        true,
                        error,
                        error_size,
                        condition ? ACTION_SKIP : mode)) {
                    return false;
                }
            }
        } else if (strcmp(command, "set") == 0) {
            char name[MARKUP_MAX_NAME_LENGTH];
            if (!read_identifier(cursor, name, sizeof(name))) {
                snprintf(error, error_size, "expected a variable name after 'set'");
                return false;
            }
            skip_space(cursor);
            if (*(*cursor)++ != '=') {
                snprintf(error, error_size, "expected '=' in the assignment");
                return false;
            }
            skip_space(cursor);
            char value[TRAMA_CONTEXT_VALUE_LENGTH];
            if (**cursor == '"' || **cursor == '\'') {
                if (!parse_string_literal(cursor, value, sizeof(value), error, error_size)) {
                    return false;
                }
            } else if (strncmp(*cursor, "true", 4) == 0 &&
                       !is_identifier_char((*cursor)[4])) {
                snprintf(value, sizeof(value), "true");
                *cursor += 4;
            } else if (strncmp(*cursor, "false", 5) == 0 &&
                       !is_identifier_char((*cursor)[5])) {
                snprintf(value, sizeof(value), "false");
                *cursor += 5;
            } else {
                ExpressionParser parser = {
                    .cursor = *cursor,
                    .skip = mode == ACTION_SKIP,
                    .context = context,
                    .error = error,
                    .error_size = error_size
                };
                double number;
                if (!parse_expression(&parser, &number)) {
                    return false;
                }
                *cursor = parser.cursor;
                snprintf(value, sizeof(value), "%.15g", number);
            }
            if (!assign(context, name, value, mode, error, error_size)) {
                return false;
            }
        } else if (strcmp(command, "toggle") == 0 ||
                   strcmp(command, "inc") == 0 ||
                   strcmp(command, "dec") == 0) {
            char name[MARKUP_MAX_NAME_LENGTH];
            if (!read_identifier(cursor, name, sizeof(name))) {
                snprintf(error, error_size, "expected a variable after '%s'", command);
                return false;
            }
            const char *current = trama_context_get(context, name);
            if (!current) {
                snprintf(error, error_size, "variable not declared: '%s'", name);
                return false;
            }
            char updated[TRAMA_CONTEXT_VALUE_LENGTH];
            if (mode == ACTION_SKIP) {
                updated[0] = '\0';
            } else if (strcmp(command, "toggle") == 0) {
                if (strcmp(current, "true") == 0) {
                    snprintf(updated, sizeof(updated), "false");
                } else if (strcmp(current, "false") == 0) {
                    snprintf(updated, sizeof(updated), "true");
                } else {
                    snprintf(error, error_size, "'toggle' needs a boolean variable");
                    return false;
                }
            } else {
                char *end = NULL;
                double number = strtod(current, &end);
                if (end == current || *end != '\0' || !isfinite(number)) {
                    snprintf(error, error_size, "'%s' needs a numeric variable", command);
                    return false;
                }
                number += strcmp(command, "inc") == 0 ? 1.0 : -1.0;
                if (!isfinite(number)) {
                    snprintf(error, error_size, "numeric result out of range");
                    return false;
                }
                snprintf(updated, sizeof(updated), "%.15g", number);
            }
            if (!assign(context, name, updated, mode, error, error_size)) {
                return false;
            }
        } else if (strcmp(command, "emit") == 0) {
            char value[TRAMA_CONTEXT_VALUE_LENGTH];
            skip_space(cursor);
            if (**cursor == '"' || **cursor == '\'') {
                if (!parse_string_literal(cursor, value, sizeof(value), error, error_size)) {
                    return false;
                }
            } else {
                char name[MARKUP_MAX_NAME_LENGTH];
                if (!read_identifier(cursor, name, sizeof(name))) {
                    snprintf(error, error_size, "expected text or a variable after 'emit'");
                    return false;
                }
                const char *stored = trama_context_get(context, name);
                if (!stored) {
                    snprintf(error, error_size, "variable not declared: '%s'", name);
                    return false;
                }
                snprintf(value, sizeof(value), "%s", stored);
            }
            if (mode == ACTION_RUN) {
                printf("%s\n", value);
                fflush(stdout);
            }
        } else if (strcmp(command, "render") == 0) {
            char path[MARKUP_MAX_VALUE_LENGTH];
            if (!read_page_path(cursor, path, sizeof(path), command, error, error_size)) {
                return false;
            }
            if (mode == ACTION_RUN) {
                context->render_requested = true;
                snprintf(context->render_path, sizeof(context->render_path), "%s", path);
            }
        } else if (strcmp(command, "replay") == 0) {
            // replay id (o "id"): reinicia las animaciones de ese elemento.
            char id[MARKUP_MAX_VALUE_LENGTH];
            skip_space(cursor);
            if (**cursor == '"' || **cursor == '\'') {
                if (!parse_string_literal(cursor, id, sizeof(id), error, error_size)) {
                    return false;
                }
            } else {
                size_t length = 0;
                while (is_identifier_char(**cursor) || **cursor == '-') {
                    if (length + 1 >= sizeof(id)) {
                        snprintf(error, error_size, "id too long after 'replay'");
                        return false;
                    }
                    id[length++] = *(*cursor)++;
                }
                id[length] = '\0';
            }
            if (!id[0]) {
                snprintf(error, error_size, "expected an element id after 'replay'");
                return false;
            }
            if (mode == ACTION_RUN) trama_animation_replay(id);
        } else if (strcmp(command, "navigate") == 0) {
            char view_id[MARKUP_MAX_NAME_LENGTH];
            char path[MARKUP_MAX_VALUE_LENGTH];
            if (!read_identifier(cursor, view_id, sizeof(view_id))) {
                snprintf(error, error_size, "expected an <outlet> id after 'navigate'");
                return false;
            }
            if (!read_page_path(cursor, path, sizeof(path), command, error, error_size)) {
                return false;
            }
            if (mode == ACTION_RUN) {
                context->view_requested = true;
                snprintf(context->view_id, sizeof(context->view_id), "%s", view_id);
                snprintf(context->view_path, sizeof(context->view_path), "%s", path);
            }
        } else {
            snprintf(error, error_size, "accion desconocida: '%s'", command);
            return false;
        }

        skip_space(cursor);
        if (**cursor == ';') {
            (*cursor)++;
        } else if (stop_at_brace && **cursor == '}') {
            continue;
        } else if (!**cursor && !stop_at_brace) {
            return true;
        } else {
            snprintf(error, error_size, "expected ';' between actions");
            return false;
        }
    }
}

static bool execute_action(
    TramaContext *context,
    const char *source,
    char *error,
    size_t error_size,
    ActionMode mode
) {
    const char *cursor = source;
    return execute_action_sequence(context, &cursor, false, error, error_size, mode);
}

bool trama_action_execute(
    TramaContext *context,
    const char *source,
    char *error,
    size_t error_size
) {
    return execute_action(context, source, error, error_size, ACTION_RUN);
}

static bool validate_action_source(
    const MarkupNode *node,
    const TramaContext *context,
    const char *source,
    char *error,
    size_t error_size
) {
    TramaContext test_context = *context;
    if (execute_action(&test_context, source, error, error_size, ACTION_CHECK)) {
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
        "onClick", "onhover", "onwheel", "onmousedown", "onmouseup",
        "onkeydown", "onkeyup", "onkey", "onresize", "onChange", "onSubmit", "onClose"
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
